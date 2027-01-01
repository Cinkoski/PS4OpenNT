/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D11 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Native Direct3D 11 WDDM User-Mode Display Driver (ps4d3d11.dll)
 *              targeting PlayStation 4 (AMD GFX7 / Sea Islands / Liverpool &
 *              Gladius) via the frozen PS4_WDDM_3D_CMD binary ABI and DXBC->GCN
 *              1.1 shader compiler.
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "ps4d3d11.h"
#include <d3d11.h>
#include <ps4/ps4_dxgi_formats.h>
#include <ps4/ps4gfx7_mip.h>
#include <ps4/ps4gfx7_bc.h>
#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4_wddm_3d_ext.h>
#include <ps4/ps4_umd_stats.h>
#include <stdio.h>
#include <string.h>

C_ASSERT(sizeof(PS4_WDDM_3D_CMD) == 4376);
C_ASSERT(PS4_3D_MAX_VS_SRVS == PS4_3D_MAX_PS_SRVS);
/* What Ps4UsesExtSrvSlots reads at a time, and the bits of the hashes of the device. */
C_ASSERT(PS4_GCN_UNUSED_BINDING == 0xFFU);
C_ASSERT(PS4_GCN_FIRST_VB_SRV + PS4_3D_EXTENDED_VBS == PS4_3D_SRV_SLOTS);
C_ASSERT((PS4_3D_SRV_SLOTS - PS4_3D_SRV_BASE_SLOTS) % sizeof(UINT64) == 0);
C_ASSERT(RTL_NUMBER_OF(((PS4_D3D11_DEVICE *)0)->AllocationHeads) == 256U);
C_ASSERT(RTL_NUMBER_OF(((PS4_D3D11_DEVICE *)0)->Links) == 64U);
C_ASSERT((PS4_3D_MRT_PATCH_OFFSET(0) & 7) == 0);
C_ASSERT((PS4_3D_CS_COUNTER_PATCH_OFFSET(0) & 7) == 0);
C_ASSERT((sizeof(PS4_3D_RTV_BINDING) & 7) == 0);
C_ASSERT(PS4_D3D11_PAGE_SIZE / sizeof(PS4_3D_PIPELINE_RESULT) <= sizeof(UINT) * 8);
C_ASSERT(PS4_GCN_VS_SO_DESC_OFFSET == PS4_3D_VS_SO_DESC_OFFSET);
C_ASSERT(PS4_GCN_VS_SO_SLOTS_DESC_OFFSET == PS4_3D_VS_SO_SLOTS_DESC_OFFSET);

#define PS4_D3D10_MAP_FLAG_DONOTWAIT        0x00100000U
#define PS4_DXGI_ERR_WASSTILLDRAWING        ((HRESULT)0x887A000AL)
#define PS4_DXGI_DDI_ERR_WASSTILLDRAWING    ((HRESULT)0x887B0001L)
#define PS4_D3D11_DSV_READ_ONLY_DEPTH       0x1U
#define PS4_D3D11_DSV_READ_ONLY_STENCIL     0x2U
#define PS4_D3D11_PS_CNTL_USE_DEFAULT       0x20UL
#define PS4_D3D11_CENTER_MULTISAMPLE_PATTERN (UINT_MAX - 1U)
#define PS4_D3D11_UAV_FLAG_APPEND          0x2U
#define PS4_D3D11_UAV_FLAG_COUNTER         0x4U

static BOOL
Ps4IsWasStillDrawing(HRESULT Hr)
{
    return (Hr == D3DDDIERR_WASSTILLDRAWING ||
            Hr == PS4_DXGI_DDI_ERR_WASSTILLDRAWING ||
            Hr == PS4_DXGI_ERR_WASSTILLDRAWING);
}
/* ============================================================================
 * Heap, Error, and Format Helpers
 * ============================================================================ */

static void *
Ps4Alloc(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}

static VOID
Ps4Free(VOID *Ptr)
{
    if (Ptr != NULL)
        HeapFree(GetProcessHeap(), 0, Ptr);
}

static VOID
Ps4SetError(PS4_D3D11_DEVICE *Dev, HRESULT Hr)
{
    if (Dev != NULL && Dev->TrialDraw && Hr == E_NOTIMPL)
    {
        Dev->TrialFailed = TRUE;
        return;
    }
    if (Dev != NULL && Dev->UMCallbacks.pfnSetErrorCb != NULL && FAILED(Hr))
        Dev->UMCallbacks.pfnSetErrorCb(Dev->hRTCoreLayer, Hr);
}

static UINT64
Ps4HashInputElements(const PS4_GCN_INPUT_ELEMENT *Elems, UINT Count)
{
    UINT64 Hash = 14695981039346656037ULL;
    const BYTE *Bytes = (const BYTE *)Elems;
    SIZE_T Len = (SIZE_T)Count * sizeof(*Elems);
    SIZE_T i;

    Hash ^= (UINT64)Count;
    Hash *= 1099511628211ULL;
    for (i = 0; i < Len; ++i)
    {
        Hash ^= (UINT64)Bytes[i];
        Hash *= 1099511628211ULL;
    }
    return Hash;
}

static UINT64
Ps4HashLinkLayout(const VOID *Layout, SIZE_T Size)
{
    const BYTE *Bytes = (const BYTE *)Layout;
    UINT64 Hash = 14695981039346656037ULL;
    SIZE_T i;

    for (i = 0; i < Size; ++i)
    {
        Hash ^= (UINT64)Bytes[i];
        Hash *= 1099511628211ULL;
    }
    return Hash;
}

#define PS4_D3D11_DXBC_DUMP_LIMIT 256U

static volatile LONG Ps4DxbcDumpLock;
static UINT64 Ps4DxbcDumpHashes[PS4_D3D11_DXBC_DUMP_LIMIT];
static UINT Ps4DxbcDumpCount;

static UINT64
Ps4HashDxbc(const UINT *Code, UINT Dwords)
{
    const BYTE *Bytes = (const BYTE *)Code;
    UINT64 Hash = 14695981039346656037ULL;
    SIZE_T Size = (SIZE_T)Dwords * sizeof(UINT);
    SIZE_T i;

    Hash ^= (UINT64)Dwords;
    Hash *= 1099511628211ULL;
    for (i = 0; i < Size; ++i)
    {
        Hash ^= (UINT64)Bytes[i];
        Hash *= 1099511628211ULL;
    }
    return Hash;
}

static VOID
Ps4WriteDumpFile(const CHAR *Path, const VOID *Data, SIZE_T Size)
{
    HANDLE File = CreateFileA(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    (VOID)WriteFile(File, Data, (DWORD)Size, NULL, NULL);
    CloseHandle(File);
}

static VOID
Ps4DumpFailedDxbc(
    _In_ const PS4_D3D11_SHADER *Shader,
    _In_ UINT64 CompileOptions,
    _In_ const PS4_GCN_PROGRAM *Program)
{
    CHAR Directory[MAX_PATH];
    CHAR Path[MAX_PATH];
    CHAR Metadata[1024];
    UINT64 Hash;
    UINT i;
    BOOL NewHash = FALSE;
    int MetadataLength;
    const CHAR *Stage;

    if (Shader == NULL || Shader->CodeCopy == NULL || Shader->CodeDwords == 0 ||
        GetEnvironmentVariableA("PS4_D3D11_DXBC_DUMP_DIR",
                                Directory, RTL_NUMBER_OF(Directory)) == 0)
        return;

    if (!CreateDirectoryA(Directory, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
        return;

    Hash = Ps4HashDxbc(Shader->CodeCopy, Shader->CodeDwords);
    while (InterlockedCompareExchange(&Ps4DxbcDumpLock, 1, 0) != 0)
        SwitchToThread();
    for (i = 0; i < Ps4DxbcDumpCount; ++i)
        if (Ps4DxbcDumpHashes[i] == Hash)
            break;
    if (i == Ps4DxbcDumpCount && Ps4DxbcDumpCount < RTL_NUMBER_OF(Ps4DxbcDumpHashes))
    {
        Ps4DxbcDumpHashes[Ps4DxbcDumpCount++] = Hash;
        NewHash = TRUE;
    }
    InterlockedExchange(&Ps4DxbcDumpLock, 0);
    if (!NewHash)
        return;

    Stage = Shader->Stage == PS4_GCN_STAGE_PS ? "ps" :
            Shader->Stage == PS4_GCN_STAGE_VS ? "vs" :
            Shader->Stage == PS4_GCN_STAGE_CS ? "cs" :
            Shader->Stage == PS4_GCN_STAGE_GS ? "gs" :
            Shader->Stage == PS4_GCN_STAGE_HS ? "hs" :
            Shader->Stage == PS4_GCN_STAGE_DS ? "ds" : "unknown";
    if (_snprintf(Path, RTL_NUMBER_OF(Path), "%s\\%s-%016I64x.dxbc",
                  Directory, Stage, Hash) < 0)
        return;
    Path[RTL_NUMBER_OF(Path) - 1] = '\0';
    Ps4WriteDumpFile(Path, Shader->CodeCopy,
                     (SIZE_T)Shader->CodeDwords * sizeof(UINT));

    MetadataLength = _snprintf(Metadata, RTL_NUMBER_OF(Metadata),
        "hash=%016I64x\r\nstage=%s\r\nbytes=%lu\r\ndwords=%lu\r\n"
        "inputs=%lu\r\noutputs=%lu\r\ncompile_options=%016I64x\r\nerror=%s\r\n",
        Hash, Stage,
        (ULONG)((SIZE_T)Shader->CodeDwords * sizeof(UINT)),
        (ULONG)Shader->CodeDwords, Shader->InputSigCount, Shader->OutputSigCount,
        CompileOptions, Program != NULL ? Program->ErrorMsg : "");
    if (MetadataLength > 0)
    {
        if (_snprintf(Path, RTL_NUMBER_OF(Path), "%s\\%s-%016I64x.txt",
                      Directory, Stage, Hash) >= 0)
        {
            Path[RTL_NUMBER_OF(Path) - 1] = '\0';
            Ps4WriteDumpFile(Path, Metadata, (SIZE_T)MetadataLength);
        }
    }
}

static VOID
Ps4DumpDraw(
    _In_ const PS4_D3D11_DEVICE *Dev,
    _In_ const PS4_D3D11_SHADER_VARIANT *Vs,
    _In_opt_ const PS4_D3D11_SHADER_VARIANT *Ps,
    _In_ BOOL SeparateSrvs)
{
    CHAR Directory[MAX_PATH];
    CHAR Path[MAX_PATH];
    CHAR Line[512];
    UINT Length, i;
    UINT VsCbMask = 0, PsCbMask = 0, VsSrvMask = 0, PsSrvMask = 0;
    UINT VsSampMask = 0, PsSampMask = 0;
    UINT VsCbBoundMask = 0, PsCbBoundMask = 0, VsSrvBoundMask = 0, PsSrvBoundMask = 0;
    const PS4_D3D11_SUBRESOURCE *Sub0 = NULL, *Sub1 = NULL;
    const PS4_D3D11_SRV *Srv0 = NULL, *Srv1 = NULL;
    HANDLE File;

    if (!Dev->DumpDraws || Dev->Vs == NULL ||
        GetEnvironmentVariableA("PS4_D3D11_DXBC_DUMP_DIR",
                                Directory, RTL_NUMBER_OF(Directory)) == 0)
        return;
    if (_snprintf(Path, RTL_NUMBER_OF(Path), "%s\\draw.log", Directory) < 0)
        return;
    Path[RTL_NUMBER_OF(Path) - 1] = '\0';
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
    {
        UINT Slot = Vs->CbSlots[i];
        if (Slot != PS4_GCN_UNUSED_BINDING)
            VsCbMask |= 1U << i;
        if (Slot != PS4_GCN_UNUSED_BINDING && Dev->VsConstantBuffers[Slot] != NULL)
            VsCbBoundMask |= 1U << i;
        if (Ps != NULL)
        {
            Slot = Ps->CbSlots[i];
            if (Slot != PS4_GCN_UNUSED_BINDING)
                PsCbMask |= 1U << i;
            if (Slot != PS4_GCN_UNUSED_BINDING && Dev->PsConstantBuffers[Slot] != NULL)
                PsCbBoundMask |= 1U << i;
        }
    }
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        if (Vs->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            VsSrvMask |= 1U << i;
        if (Vs->SrvSlots[i] != PS4_GCN_UNUSED_BINDING &&
            Dev->VsSrvs[Vs->SrvSlots[i]] != NULL)
            VsSrvBoundMask |= 1U << i;
        if (Ps != NULL && Ps->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            PsSrvMask |= 1U << i;
        if (Ps != NULL && Ps->SrvSlots[i] != PS4_GCN_UNUSED_BINDING &&
            Dev->PsSrvs[Ps->SrvSlots[i]] != NULL)
            PsSrvBoundMask |= 1U << i;
    }
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        if (Vs->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
            VsSampMask |= 1U << i;
        if (Ps != NULL && Ps->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
            PsSampMask |= 1U << i;
    }
    if (Ps != NULL && Ps->SrvSlots[0] != PS4_GCN_UNUSED_BINDING)
        Srv0 = Dev->PsSrvs[Ps->SrvSlots[0]];
    if (Ps != NULL && Ps->SrvSlots[1] != PS4_GCN_UNUSED_BINDING)
        Srv1 = Dev->PsSrvs[Ps->SrvSlots[1]];
    if (Srv0 != NULL && Srv0->Resource != NULL &&
        Srv0->Subresource < Srv0->Resource->SubresourceCount)
        Sub0 = &Srv0->Resource->Subresources[Srv0->Subresource];
    if (Srv1 != NULL && Srv1->Resource != NULL &&
        Srv1->Subresource < Srv1->Resource->SubresourceCount)
        Sub1 = &Srv1->Resource->Subresources[Srv1->Subresource];
    Length = (UINT)_snprintf(Line, RTL_NUMBER_OF(Line),
        "vs=%016I64x ps=%016I64x separate=%lu vc=%08x pc=%08x vcb=%04x pcb=%04x "
        "vcbb=%04x pcbb=%04x vsrv=%04x psrv=%04x vsrb=%04x psrb=%04x samp=%04x psamp=%04x "
        "s0=%u/%u/%u:%ux%ux%u p=%u/%u s1=%u/%u/%u:%ux%ux%u p=%u/%u\r\n",
        Ps4HashDxbc(Dev->Vs->CodeCopy, Dev->Vs->CodeDwords),
        Dev->Ps != NULL ? Ps4HashDxbc(Dev->Ps->CodeCopy, Dev->Ps->CodeDwords) : 0ULL,
        (ULONG)SeparateSrvs,
        Vs->ParamCount, Ps != NULL ? Ps->ParamCount : 0U,
        VsCbMask, PsCbMask, VsCbBoundMask, PsCbBoundMask,
        VsSrvMask, PsSrvMask, VsSrvBoundMask, PsSrvBoundMask, VsSampMask, PsSampMask,
        Srv0 ? Srv0->DxgiFormat : 0U, Srv0 ? Srv0->Ps4Format : 0U,
        Srv0 ? Srv0->Dimension : 0U, Sub0 ? Sub0->Width : 0U, Sub0 ? Sub0->Height : 0U,
        Sub0 ? Sub0->Depth : 0U, Sub0 ? Sub0->RowPitch : 0U, Sub0 ? Sub0->SlicePitch : 0U,
        Srv1 ? Srv1->DxgiFormat : 0U, Srv1 ? Srv1->Ps4Format : 0U,
        Srv1 ? Srv1->Dimension : 0U, Sub1 ? Sub1->Width : 0U, Sub1 ? Sub1->Height : 0U,
        Sub1 ? Sub1->Depth : 0U, Sub1 ? Sub1->RowPitch : 0U, Sub1 ? Sub1->SlicePitch : 0U);
    if (Length == 0 || Length >= RTL_NUMBER_OF(Line))
        return;
    File = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                       OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    (VOID)WriteFile(File, Line, Length, NULL, NULL);
    CloseHandle(File);
}

static BOOL
Ps4DxgiIsBlockCompressed(DXGI_FORMAT Format)
{
    return (Ps4FormatInfo(Ps4DxgiFormatInfo(Format)->Ps4Format)->Flags & PS4_FMT_BLOCK) != 0U;
}

static UINT
Ps4DxgiFormatBpp(DXGI_FORMAT Format)
{
    const UINT Bytes = Ps4DxgiFormatInfo(Format)->Bytes;

    return Bytes != 0U ? Bytes : 4U;
}

static PS4_3D_FORMAT
Ps4DxgiToPs4Format(DXGI_FORMAT Format)
{
    return (PS4_3D_FORMAT)Ps4DxgiFormatInfo(Format)->Ps4Format;
}

/* The format of a texture or its view, UNKNOWN if its gate is off. */
static PS4_3D_FORMAT
Ps4DxgiToTextureFormat(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT Format)
{
    const PS4_DXGI_FORMAT_INFO *Info = Ps4DxgiFormatInfo(Format);

    return (Info->Flags & PS4_DXGI_EXTRA) != 0U && !Dev->HasTextureFormats ?
        PS4_3D_FMT_UNKNOWN : (PS4_3D_FORMAT)Info->Ps4Format;
}

static BOOL
Ps4DxgiIsPacked422(DXGI_FORMAT Format)
{
    return Format == DXGI_FORMAT_R8G8_B8G8_UNORM || Format == DXGI_FORMAT_G8R8_G8B8_UNORM;
}

static BOOL
Ps4IsBgraOrBgrxFormat(DXGI_FORMAT Format, BOOL *OutIsBgrx)
{
    switch (Format)
    {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            if (OutIsBgrx != NULL) *OutIsBgrx = FALSE;
            return TRUE;
        case DXGI_FORMAT_B8G8R8X8_UNORM:
        case DXGI_FORMAT_B8G8R8X8_TYPELESS:
        case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
            if (OutIsBgrx != NULL) *OutIsBgrx = TRUE;
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4IsDepthFormat(DXGI_FORMAT Format)
{
    return (Ps4DxgiFormatInfo(Format)->Flags & PS4_DXGI_DEPTH) != 0U;
}

static BOOL
Ps4MsaaColorFormatSupported(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT Format)
{
    return (Dev->HasMsaaRgba8 && Format == DXGI_FORMAT_R8G8B8A8_UNORM) ||
           (Dev->HasMsaaBgra8 && Format == DXGI_FORMAT_B8G8R8A8_UNORM) ||
           (Dev->HasExperimentalMsaaSrgb && Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) ||
           (Dev->HasExperimentalMsaaInteger &&
            (Format == DXGI_FORMAT_R8G8B8A8_UINT || Format == DXGI_FORMAT_R8G8B8A8_SINT)) ||
           (Dev->HasExperimentalMsaaPackedColor &&
            (Format == DXGI_FORMAT_R10G10B10A2_UNORM || Format == DXGI_FORMAT_R11G11B10_FLOAT ||
             Format == DXGI_FORMAT_R16G16_UNORM || Format == DXGI_FORMAT_R16G16_FLOAT ||
             Format == DXGI_FORMAT_R32_FLOAT)) ||
           (Dev->HasExperimentalMsaaColor64 &&
            (Format == DXGI_FORMAT_R16G16B16A16_UNORM || Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
             Format == DXGI_FORMAT_R32G32_FLOAT)) ||
           (Dev->HasExperimentalMsaaColor128 && Format == DXGI_FORMAT_R32G32B32A32_FLOAT) ||
           (Dev->HasExperimentalMsaaColorNarrow &&
            (Format == DXGI_FORMAT_R8_UNORM || Format == DXGI_FORMAT_R8G8_UNORM ||
             Format == DXGI_FORMAT_R16_UNORM || Format == DXGI_FORMAT_R16_FLOAT)) ||
           (Dev->HasExperimentalMsaaFormats && Format != DXGI_FORMAT_B8G8R8X8_UNORM_SRGB &&
            Ps4WddmIsMsaaExtendedFormat(Ps4DxgiToPs4Format(Format))) ||
           (Dev->HasExperimentalMsaaOpaqueFormats &&
            (Format == DXGI_FORMAT_B5G6R5_UNORM || Format == DXGI_FORMAT_B8G8R8X8_UNORM ||
             (Dev->HasExperimentalMsaaFormats && Format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)));
}

/* The typeless group of a format that can have samples, UNKNOWN for other formats. */
static DXGI_FORMAT
Ps4MsaaTypelessFormat(DXGI_FORMAT Format)
{
    const PS4_DXGI_FORMAT_INFO *Info = Ps4DxgiFormatInfo(Format);

    return (Info->Flags & PS4_DXGI_MSAA) != 0U ? (DXGI_FORMAT)Info->Typeless : DXGI_FORMAT_UNKNOWN;
}

/* TRUE for a typeless format whose color views can have samples. */
static BOOL
Ps4MsaaTypelessColorSupported(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT Format)
{
    return Dev->HasExperimentalMsaaFormats && Format != DXGI_FORMAT_UNKNOWN &&
           Format != DXGI_FORMAT_R24G8_TYPELESS && Format != DXGI_FORMAT_R32G8X24_TYPELESS &&
           (Dev->HasExperimentalMsaaOpaqueFormats || Format != DXGI_FORMAT_B8G8R8X8_TYPELESS) &&
           Ps4MsaaTypelessFormat(Format) == Format;
}

/* TRUE if a color view of ViewFormat fits a multisampled resource of ResourceFormat. */
static BOOL
Ps4MsaaColorViewSupported(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT ResourceFormat, DXGI_FORMAT ViewFormat)
{
    return Ps4MsaaColorFormatSupported(Dev, ViewFormat) &&
           (ViewFormat == ResourceFormat ||
            (Ps4MsaaTypelessColorSupported(Dev, ResourceFormat) &&
             Ps4MsaaTypelessFormat(ViewFormat) == ResourceFormat));
}

/* Depth and color with samples have different tiling, even in one typeless group. */
static BOOL
Ps4MsaaCopyCompatible(const PS4_D3D11_RESOURCE *Dst, const PS4_D3D11_RESOURCE *Src)
{
    const BOOL Depth = Ps4WddmIsMsaaDepthFormat(Src->Ps4Format);

    return Src->MsaaSamples && Src->MsaaSamples == Dst->MsaaSamples &&
           Depth == Ps4WddmIsMsaaDepthFormat(Dst->Ps4Format) &&
           (!Depth || Src->Ps4Format == Dst->Ps4Format) &&
           (Src->DxgiFormat == Dst->DxgiFormat ||
            (Ps4MsaaTypelessFormat(Src->DxgiFormat) != DXGI_FORMAT_UNKNOWN &&
             Ps4MsaaTypelessFormat(Src->DxgiFormat) == Ps4MsaaTypelessFormat(Dst->DxgiFormat)));
}

static BOOL
Ps4ExperimentalMsaaDepthFormat(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT Format)
{
    return (Dev->HasExperimentalMsaaDepth &&
            (Format == DXGI_FORMAT_D16_UNORM || Format == DXGI_FORMAT_D32_FLOAT ||
             Format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)) ||
           (Dev->HasExperimentalMsaaD24S8 && Format == DXGI_FORMAT_D24_UNORM_S8_UINT);
}

static ULONG
Ps4ExperimentalMsaaDepthResourceFormat(const PS4_D3D11_DEVICE *Dev, DXGI_FORMAT Format)
{
    if (Dev->HasExperimentalMsaaDepthSrv && Format == DXGI_FORMAT_R32_TYPELESS)
        return PS4_3D_FMT_D32_FLOAT;
    if (Dev->HasExperimentalMsaaD16Srv && Format == DXGI_FORMAT_R16_TYPELESS)
        return PS4_3D_FMT_D16_UNORM;
    if (Dev->HasExperimentalMsaaD32S8Srvs && Format == DXGI_FORMAT_R32G8X24_TYPELESS)
        return PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
    /* D24S8 has the planes of D32S8, so the same probe covers reading them. */
    if (Dev->HasExperimentalMsaaD24S8 && Dev->HasExperimentalMsaaD32S8Srvs && Format == DXGI_FORMAT_R24G8_TYPELESS)
        return PS4_3D_FMT_D24_UNORM_S8_UINT;
    return PS4_3D_FMT_UNKNOWN;
}

/* The only depth-stencil view of a multisampled typeless resource. */
static DXGI_FORMAT
Ps4MsaaTypelessDsvFormat(DXGI_FORMAT Format)
{
    switch (Format)
    {
        case DXGI_FORMAT_R16_TYPELESS:
            return DXGI_FORMAT_D16_UNORM;
        case DXGI_FORMAT_R32_TYPELESS:
            return DXGI_FORMAT_D32_FLOAT;
        case DXGI_FORMAT_R24G8_TYPELESS:
            return DXGI_FORMAT_D24_UNORM_S8_UINT;
        case DXGI_FORMAT_R32G8X24_TYPELESS:
            return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        default:
            return DXGI_FORMAT_UNKNOWN;
    }
}

static ULONG
Ps4MsaaDepthViewFormat(ULONG ResourceFormat, DXGI_FORMAT ViewFormat)
{
    switch (ResourceFormat)
    {
        case PS4_3D_FMT_D16_UNORM:
            return ViewFormat == DXGI_FORMAT_R16_UNORM ? ResourceFormat : PS4_3D_FMT_UNKNOWN;
        case PS4_3D_FMT_D32_FLOAT:
            return ViewFormat == DXGI_FORMAT_R32_FLOAT ? ResourceFormat : PS4_3D_FMT_UNKNOWN;
        case PS4_3D_FMT_D32_FLOAT_S8X24_UINT:
            if (ViewFormat == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS)
                return PS4_3D_FMT_MSAA_D32S8_Z;
            if (ViewFormat == DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)
                return PS4_3D_FMT_MSAA_D32S8_S;
            break;
        case PS4_3D_FMT_D24_UNORM_S8_UINT:
            if (ViewFormat == DXGI_FORMAT_R24_UNORM_X8_TYPELESS)
                return PS4_3D_FMT_MSAA_D32S8_Z;
            if (ViewFormat == DXGI_FORMAT_X24_TYPELESS_G8_UINT)
                return PS4_3D_FMT_MSAA_D32S8_S;
            break;
    }
    return PS4_3D_FMT_UNKNOWN;
}

static BOOL
Ps4MsaaSlicePitch(UINT AllocationBytes, UINT ArraySize, UINT *SlicePitch)
{
    const UINT64 PageMask = (1ULL << PS4_GFX7_MSAA_SLICE_PAGE_SHIFT) - 1ULL;
    /* Each patched slice needs its own worst-case GPU-base alignment slack. */
    const UINT64 Pitch = ((UINT64)AllocationBytes + PageMask) & ~PageMask;

    if (!Pitch || !ArraySize || Pitch > ((UINT64)UINT_MAX & ~PageMask) / ArraySize)
        return FALSE;
    *SlicePitch = (UINT)Pitch;
    return TRUE;
}

static BOOL
Ps4HasSeparateStencilPlane(DXGI_FORMAT DxgiFormat, PS4_3D_FORMAT Ps4Format)
{
    if (Ps4WddmDsvHasStencil(Ps4Format))
        return TRUE;

    switch (DxgiFormat)
    {
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
        case DXGI_FORMAT_X24_TYPELESS_G8_UINT:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        case DXGI_FORMAT_R32G8X24_TYPELESS:
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4IsPitchAlignedForCb(UINT RowPitch, UINT Bpp)
{
    UINT PitchPixels;

    if (Bpp == 0U || RowPitch == 0U || (RowPitch % Bpp) != 0U)
        return FALSE;

    PitchPixels = RowPitch / Bpp;
    return (PitchPixels >= 8U && (PitchPixels & 7U) == 0U);
}

static UINT
Ps4AlignTextureRowPitch(UINT Width, UINT Bpp, BOOL IsBlockCompressed)
{
    UINT ElemsX;
    UINT RawBytes;
    UINT Align = PS4_D3D11_SURFACE_ALIGN;

    if (Bpp == 0)
        Bpp = 4;

    /*
     * GFX7 (CIK) ARRAY_LINEAR_ALIGNED requires PitchElems % 64 == 0 and 256B
     * row alignment so 1D/2D arrays, 3D volumes, cubemaps, and BC1-BC7 slices
     * address uniformly with zero inter-slice padding. For 4-BPP BGRA8/RGBA8
     * max(256, 64*4) == 256, preserving exact DWM/primary pitch compatibility.
     */
    ElemsX = IsBlockCompressed ? ((Width + 3U) / 4U) : Width;
    if (ElemsX == 0)
        ElemsX = 1;
    RawBytes = ElemsX * Bpp;
    if (64U * Bpp > Align)
        Align = 64U * Bpp;
    if (RawBytes == 0)
        RawBytes = Align;
    /* 12-byte texels have an alignment that is not a power of two. */
    return (RawBytes + Align - 1U) / Align * Align;
}

static VOID
Ps4UploadBcBlocks(BYTE *Dst, UINT DstPitch, UINT DstX, UINT DstY,
                  const BYTE *Src, UINT SrcPitch, UINT Width, UINT Height, UINT BlockBytes)
{
    UINT X, Y;
    for (Y = 0; Y < Height; ++Y)
    {
        for (X = 0; X < Width; ++X)
        {
            ULONG Offset = Ps4Gfx7BcBlockOffset(DstX + X, DstY + Y, DstPitch, BlockBytes);
            memcpy(Dst + Offset, Src + (SIZE_T)Y * SrcPitch + X * BlockBytes, BlockBytes);
        }
    }
}

/* From the start of the allocation to the stencil of a tiled slice that has one. */
static UINT
Ps4StencilOffset(const PS4_D3D11_SUBRESOURCE *Sub)
{
    return Sub->StencilOffset ? Sub->StencilOffset : Sub->Offset +
        Ps4AlignUpU32(Sub->RowPitch * Ps4AlignUpU32(Sub->Height, 8U), PS4_D3D11_SURFACE_ALIGN);
}

/* DsvStencilOffset of a record. */
static ULONG
Ps4DsvStencilOffset(const PS4_D3D11_SUBRESOURCE *Sub)
{
    return Sub->StencilOffset ? (Sub->StencilOffset - Sub->Offset) / 256U : 0UL;
}

/*
 * Adds HTILE behind the planes of a depth texture with one subresource. The bind flags leave
 * the DB, copies and updates as its only writers.
 */
static VOID
Ps4PlaceHtile(const PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, UINT *Size)
{
    const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[0];
    const ULONG Format = Ps4HasSeparateStencilPlane(Res->DxgiFormat, Res->Ps4Format) ? PS4_3D_FMT_D24_UNORM_S8_UINT :
                         Res->BytesPerPixel == 2U ? PS4_3D_FMT_D16_UNORM : PS4_3D_FMT_D32_FLOAT;
    ULONGLONG Offset, Bytes;

    if (!Dev->HasHtile || !Res->DepthTiled || Res->SubresourceCount != 1U ||
        Res->Dimension != D3D10DDIRESOURCE_TEXTURE2D || Res->Usage != D3D10_DDI_USAGE_DEFAULT ||
        Res->MapFlags != 0 || Res->MiscFlags != 0 || Res->IsPrimary || Res->IsShared ||
        (Res->BindFlags & ~D3D10_DDI_BIND_SHADER_RESOURCE) != D3D10_DDI_BIND_DEPTH_STENCIL ||
        !Ps4WddmHtileLayout(Format, Sub->Width, Sub->Height, Sub->RowPitch, &Offset, &Bytes) ||
        Offset < *Size || Offset + Bytes > UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U))
        return;
    Res->HtileOffset = (UINT)Offset;
    *Size = (UINT)(Offset + Bytes);
}

/* Something other than a record with HTILE writes the depth. */
static VOID
Ps4DropHtile(PS4_D3D11_RESOURCE *Res)
{
    Res->HtileEpoch = 0U;
}

/*
 * Lets a record that is about to be queued use HTILE. A clear of the whole depth plane starts
 * the use, because the KMD never skips it. The caller has set the DSV fields of the record.
 */
static VOID
Ps4UseHtile(const PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, PS4_WDDM_3D_CMD *Cmd, BOOL WholeClear)
{
    const ULONG Flags = Cmd->DrawFlags;
    ULONGLONG Offset, Bytes;

    if (Res->HtileOffset == 0U || (!WholeClear && Res->HtileEpoch != Dev->HtileEpoch))
        return;
    Cmd->DrawFlags |= PS4_3D_DRAW_HTILE;
    if (Res->HtileEpoch != Dev->HtileEpoch)
        Cmd->DrawFlags |= PS4_3D_DRAW_HTILE_RESET;
    if (Ps4WddmRecordHtile(Cmd, &Offset, &Bytes) && Offset == Res->HtileOffset)
    {
        Res->HtileEpoch = Dev->HtileEpoch;
        return;
    }
    Cmd->DrawFlags = Flags;
    Ps4DropHtile(Res);
}

static VOID
Ps4GetDepthSlice(const PS4_D3D11_RESOURCE *Res, const PS4_D3D11_SUBRESOURCE *Sub, VOID *Base, PS4_DEPTH_SLICE *Out)
{
    Out->Texels = (BYTE *)Base + Sub->Offset;
    Out->Stencil = Res->DepthTiled && Ps4HasSeparateStencilPlane(Res->DxgiFormat, Res->Ps4Format) ?
        (BYTE *)Base + Ps4StencilOffset(Sub) : NULL;
    Out->RowPitch = Sub->RowPitch;
    Out->TexelBytes = Res->BytesPerPixel;
    Out->Tiled = Res->DepthTiled;
    Out->IsD24 = Res->Ps4Format == PS4_3D_FMT_D24_UNORM_S8_UINT;
}

/*
 * Copies texels between slices of the same format. A tiled slice keeps the depth of D24S8 as
 * a float, and its stencil in a plane of its own.
 */
static VOID
Ps4CopyDepthTexels(const PS4_DEPTH_SLICE *Dst, UINT DstX, UINT DstY,
                   const PS4_DEPTH_SLICE *Src, UINT SrcX, UINT SrcY, UINT Width, UINT Height)
{
    const PS4_DEPTH_SLICE *Tiled = Dst->Tiled ? Dst : Src;
    const PS4_DEPTH_SLICE *Linear = Dst->Tiled ? Src : Dst;
    UINT x, y;

    for (y = 0; y < Height; ++y)
        for (x = 0; x < Width; ++x)
        {
            const UINT DstTile = Ps4Gfx7BcBlockOffset(DstX + x, DstY + y, Dst->RowPitch, Dst->TexelBytes);
            const UINT SrcTile = Ps4Gfx7BcBlockOffset(SrcX + x, SrcY + y, Src->RowPitch, Src->TexelBytes);
            BYTE *To = Dst->Texels +
                (Dst->Tiled ? DstTile : (SIZE_T)(DstY + y) * Dst->RowPitch + (DstX + x) * Dst->TexelBytes);
            const BYTE *From = Src->Texels +
                (Src->Tiled ? SrcTile : (SIZE_T)(SrcY + y) * Src->RowPitch + (SrcX + x) * Src->TexelBytes);
            BYTE *StencilTo = Dst->Stencil ? Dst->Stencil + DstTile / Dst->TexelBytes : NULL;
            const BYTE *StencilFrom = Src->Stencil ? Src->Stencil + SrcTile / Src->TexelBytes : NULL;
            ULONG Bits;
            FLOAT Value;

            if (Dst->Tiled == Src->Tiled || Tiled->Stencil == NULL)
            {
                memcpy(To, From, Tiled->TexelBytes < Linear->TexelBytes ? Tiled->TexelBytes : Linear->TexelBytes);
                if (StencilTo != NULL && StencilFrom != NULL)
                    *StencilTo = *StencilFrom;
            }
            else if (!Tiled->IsD24)
            {
                /* D32_FLOAT_S8X24: the stencil follows the depth, then 24 unused bits. */
                memcpy(To, From, sizeof(FLOAT));
                if (Dst->Tiled)
                    *StencilTo = From[4];
                else
                {
                    Bits = *StencilFrom;
                    memcpy(To + 4, &Bits, sizeof(Bits));
                }
            }
            else if (Dst->Tiled)
            {
                memcpy(&Bits, From, sizeof(Bits));
                Value = (FLOAT)((double)(Bits & 0xFFFFFFU) / 16777215.0);
                memcpy(To, &Value, sizeof(Value));
                *StencilTo = (BYTE)(Bits >> 24);
            }
            else
            {
                memcpy(&Value, From, sizeof(Value));
                Value = Value > 0.0f ? (Value < 1.0f ? Value : 1.0f) : 0.0f;
                Bits = (ULONG)((double)Value * 16777215.0 + 0.5) | ((ULONG)*StencilFrom << 24);
                memcpy(To, &Bits, sizeof(Bits));
            }
        }
}

/* The texels of an application, for Ps4CopyDepthTexels. */
static VOID
Ps4GetDepthSource(const PS4_D3D11_RESOURCE *Res, const VOID *Data, UINT RowPitch, UINT Width, PS4_DEPTH_SLICE *Out)
{
    Out->Texels = (BYTE *)(ULONG_PTR)Data;
    Out->Stencil = NULL;
    /* A tiled D32S8 texture has only the depth in its texels. */
    Out->TexelBytes = Res->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT ? 8U : Res->BytesPerPixel;
    Out->RowPitch = RowPitch ? RowPitch : Width * Out->TexelBytes;
    Out->Tiled = FALSE;
    Out->IsD24 = Res->Ps4Format == PS4_3D_FMT_D24_UNORM_S8_UINT;
}

static UINT
Ps4CalcSubresourceSlicePitch(
    UINT Width,
    UINT Height,
    UINT RowPitch,
    UINT Bpp,
    DXGI_FORMAT DxgiFormat,
    PS4_3D_FORMAT Ps4Format,
    BOOL IsDepth,
    BOOL IsBlockCompressed)
{
    UINT HeightAligned;
    UINT DepthPlaneBytes;

    if (!IsDepth)
    {
        UINT ElemsY = IsBlockCompressed ? ((Height + 3U) / 4U) : Height;
        if (ElemsY == 0)
            ElemsY = 1;
        return RowPitch * ElemsY;
    }

    HeightAligned = Ps4AlignUpU32(Height, 8U);
    DepthPlaneBytes = RowPitch * HeightAligned;
    if (Ps4HasSeparateStencilPlane(DxgiFormat, Ps4Format))
    {
        UINT MinStencilPitch = Ps4AlignUpU32(Width, 8U);
        UINT StencilPitch = (Bpp > 0U) ? (RowPitch / Bpp) : MinStencilPitch;
        if (StencilPitch < MinStencilPitch)
            StencilPitch = MinStencilPitch;
        return Ps4AlignUpU32(DepthPlaneBytes, PS4_D3D11_SURFACE_ALIGN) +
               Ps4AlignUpU32(StencilPitch * HeightAligned, PS4_D3D11_SURFACE_ALIGN);
    }

    return DepthPlaneBytes;
}

/* Control points of a patch list, otherwise zero. */
static UINT
Ps4PatchControlPoints(D3D10_DDI_PRIMITIVE_TOPOLOGY Topo)
{
    const UINT First = (UINT)D3D11_DDI_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST;

    return (UINT)Topo >= First && (UINT)Topo - First < PS4_GFX7_TESS_MAX_POINTS ? (UINT)Topo - First + 1U : 0U;
}

static ULONG
Ps4TranslateTopology(D3D10_DDI_PRIMITIVE_TOPOLOGY Topo)
{
    switch (Topo)
    {
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_POINTLIST:
            return PS4_3D_TOPO_POINTLIST;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST:
            return PS4_3D_TOPO_LINELIST;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINELIST_ADJ:
            return PS4_3D_TOPO_LINELIST_ADJ;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP:
            return PS4_3D_TOPO_LINESTRIP;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ:
            return PS4_3D_TOPO_LINESTRIP_ADJ;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP:
            return PS4_3D_TOPO_TRISTRIP;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ:
            return PS4_3D_TOPO_TRISTRIP_ADJ;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ:
            return PS4_3D_TOPO_TRILIST_ADJ;
        case D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST:
            return PS4_3D_TOPO_TRILIST;
        default:
            return Ps4PatchControlPoints(Topo) ? PS4_3D_TOPO_PATCHLIST : 0UL;
    }
}

static ULONG
Ps4PrimitiveCountFromVertices(ULONG Topology, ULONG Count)
{
    switch (Topology)
    {
        case PS4_3D_TOPO_POINTLIST:
            return Count;
        case PS4_3D_TOPO_LINELIST:
            return Count / 2U;
        case PS4_3D_TOPO_LINESTRIP:
            return (Count >= 2U) ? (Count - 1U) : 0U;
        case PS4_3D_TOPO_TRISTRIP:
            return (Count >= 3U) ? (Count - 2U) : 0U;
        case PS4_3D_TOPO_LINELIST_ADJ:
            return Count / 4U;
        case PS4_3D_TOPO_LINESTRIP_ADJ:
            return (Count >= 4U) ? (Count - 3U) : 0U;
        case PS4_3D_TOPO_TRILIST_ADJ:
            return Count / 6U;
        case PS4_3D_TOPO_TRISTRIP_ADJ:
            return (Count >= 6U) ? (Count / 2U - 2U) : 0U;
        case PS4_3D_TOPO_TRILIST:
            return Count / 3U;
        default:
            return 0U;
    }
}

static ULONG
Ps4TranslateBlendFactor(D3D10_DDI_BLEND Blend)
{
    switch (Blend)
    {
        case D3D10_DDI_BLEND_ZERO:            return PS4_3D_BLEND_ZERO;
        case D3D10_DDI_BLEND_ONE:             return PS4_3D_BLEND_ONE;
        case D3D10_DDI_BLEND_SRC_COLOR:       return PS4_3D_BLEND_SRC_COLOR;
        case D3D10_DDI_BLEND_INV_SRC_COLOR:   return PS4_3D_BLEND_INV_SRC_COLOR;
        case D3D10_DDI_BLEND_SRC_ALPHA:       return PS4_3D_BLEND_SRC_ALPHA;
        case D3D10_DDI_BLEND_INV_SRC_ALPHA:   return PS4_3D_BLEND_INV_SRC_ALPHA;
        case D3D10_DDI_BLEND_DEST_ALPHA:      return PS4_3D_BLEND_DEST_ALPHA;
        case D3D10_DDI_BLEND_INV_DEST_ALPHA:  return PS4_3D_BLEND_INV_DEST_ALPHA;
        case D3D10_DDI_BLEND_DEST_COLOR:      return PS4_3D_BLEND_DEST_COLOR;
        case D3D10_DDI_BLEND_INV_DEST_COLOR:  return PS4_3D_BLEND_INV_DEST_COLOR;
        case D3D10_DDI_BLEND_SRC_ALPHASAT:    return PS4_3D_BLEND_SRC_ALPHA_SAT;
        case D3D10_DDI_BLEND_BLEND_FACTOR:    return PS4_3D_BLEND_BLEND_FACTOR;
        case D3D10_DDI_BLEND_INVBLEND_FACTOR: return PS4_3D_BLEND_INV_BLEND_FACTOR;
        case D3D10_DDI_BLEND_SRC1_COLOR:      return PS4_3D_BLEND_SRC1_COLOR;
        case D3D10_DDI_BLEND_INV_SRC1_COLOR:  return PS4_3D_BLEND_INV_SRC1_COLOR;
        case D3D10_DDI_BLEND_SRC1_ALPHA:      return PS4_3D_BLEND_SRC1_ALPHA;
        case D3D10_DDI_BLEND_INV_SRC1_ALPHA:  return PS4_3D_BLEND_INV_SRC1_ALPHA;
        default:                              return PS4_3D_BLEND_ONE;
    }
}

static ULONG
Ps4BlendFactorForOpaqueTarget(ULONG Factor)
{
    switch (Factor)
    {
        case PS4_3D_BLEND_DEST_ALPHA:
            return PS4_3D_BLEND_ONE;
        case PS4_3D_BLEND_INV_DEST_ALPHA:
        case PS4_3D_BLEND_SRC_ALPHA_SAT:
            return PS4_3D_BLEND_ZERO;
        default:
            return Factor;
    }
}

static ULONG
Ps4TranslateBlendOp(D3D10_DDI_BLEND_OP Op)
{
    switch (Op)
    {
        case D3D10_DDI_BLEND_OP_ADD:          return PS4_3D_BLEND_OP_ADD;
        case D3D10_DDI_BLEND_OP_SUBTRACT:     return PS4_3D_BLEND_OP_SUBTRACT;
        case D3D10_DDI_BLEND_OP_REV_SUBTRACT: return PS4_3D_BLEND_OP_REV_SUBTRACT;
        case D3D10_DDI_BLEND_OP_MIN:          return PS4_3D_BLEND_OP_MIN;
        case D3D10_DDI_BLEND_OP_MAX:          return PS4_3D_BLEND_OP_MAX;
        default:                              return PS4_3D_BLEND_OP_ADD;
    }
}

static ULONG
Ps4TranslateComparison(D3D10_DDI_COMPARISON_FUNC Func)
{
    switch (Func)
    {
        case D3D10_DDI_COMPARISON_NEVER:         return PS4_3D_CMP_NEVER;
        case D3D10_DDI_COMPARISON_LESS:          return PS4_3D_CMP_LESS;
        case D3D10_DDI_COMPARISON_EQUAL:         return PS4_3D_CMP_EQUAL;
        case D3D10_DDI_COMPARISON_LESS_EQUAL:    return PS4_3D_CMP_LESS_EQUAL;
        case D3D10_DDI_COMPARISON_GREATER:       return PS4_3D_CMP_GREATER;
        case D3D10_DDI_COMPARISON_NOT_EQUAL:     return PS4_3D_CMP_NOT_EQUAL;
        case D3D10_DDI_COMPARISON_GREATER_EQUAL: return PS4_3D_CMP_GREATER_EQUAL;
        case D3D10_DDI_COMPARISON_ALWAYS:        return PS4_3D_CMP_ALWAYS;
        default:                                 return PS4_3D_CMP_LESS;
    }
}

static ULONG
Ps4TranslateStencilOp(D3D10_DDI_STENCIL_OP Op)
{
    switch (Op)
    {
        case D3D10_DDI_STENCIL_OP_KEEP:     return PS4_3D_STENCIL_OP_KEEP;
        case D3D10_DDI_STENCIL_OP_ZERO:     return PS4_3D_STENCIL_OP_ZERO;
        case D3D10_DDI_STENCIL_OP_REPLACE:  return PS4_3D_STENCIL_OP_REPLACE;
        case D3D10_DDI_STENCIL_OP_INCR_SAT: return PS4_3D_STENCIL_OP_INCR_SAT;
        case D3D10_DDI_STENCIL_OP_DECR_SAT: return PS4_3D_STENCIL_OP_DECR_SAT;
        case D3D10_DDI_STENCIL_OP_INVERT:   return PS4_3D_STENCIL_OP_INVERT;
        case D3D10_DDI_STENCIL_OP_INCR:     return PS4_3D_STENCIL_OP_INCR;
        case D3D10_DDI_STENCIL_OP_DECR:     return PS4_3D_STENCIL_OP_DECR;
        default:                            return PS4_3D_STENCIL_OP_KEEP;
    }
}

static ULONG
Ps4TranslateCullMode(D3D10_DDI_CULL_MODE Mode)
{
    switch (Mode)
    {
        case D3D10_DDI_CULL_NONE:  return PS4_3D_CULL_NONE;
        case D3D10_DDI_CULL_FRONT: return PS4_3D_CULL_FRONT;
        case D3D10_DDI_CULL_BACK:
        default:                   return PS4_3D_CULL_BACK;
    }
}

static ULONG
Ps4TranslateAddressMode(D3D10_DDI_TEXTURE_ADDRESS_MODE Mode)
{
    switch (Mode)
    {
        case D3D10_DDI_TEXTURE_ADDRESS_WRAP:       return PS4_3D_ADDR_WRAP;
        case D3D10_DDI_TEXTURE_ADDRESS_MIRROR:     return PS4_3D_ADDR_MIRROR;
        case D3D10_DDI_TEXTURE_ADDRESS_CLAMP:      return PS4_3D_ADDR_CLAMP;
        case D3D10_DDI_TEXTURE_ADDRESS_BORDER:     return PS4_3D_ADDR_BORDER;
        case D3D10_DDI_TEXTURE_ADDRESS_MIRRORONCE: return PS4_3D_ADDR_MIRROR_ONCE;
        default:                                   return PS4_3D_ADDR_CLAMP;
    }
}

/* ============================================================================
 * WDDM Allocation, Locking, and Command Buffer Submission
 * ============================================================================ */

static HRESULT
Ps4AllocateStandaloneLinear(
    PS4_D3D11_DEVICE *Dev,
    UINT ByteSize,
    D3DKMT_HANDLE *OutAlloc,
    UINT *OutAlignedBytes)
{
    D3DDDICB_ALLOCATE Alloc;
    D3DDDI_ALLOCATIONINFO Info;
    UINT LinearSize;
    HRESULT Hr;

    if (OutAlloc == NULL)
        return E_INVALIDARG;
    *OutAlloc = 0;

    LinearSize = Ps4AlignUpU32(ByteSize ? ByteSize : PS4_D3D11_PAGE_SIZE, PS4_D3D11_PAGE_SIZE);
    ZeroMemory(&Info, sizeof(Info));
    Info.pPrivateDriverData = &LinearSize;
    Info.PrivateDriverDataSize = sizeof(LinearSize);

    ZeroMemory(&Alloc, sizeof(Alloc));
    Alloc.hResource = NULL;
    Alloc.NumAllocations = 1;
    Alloc.pAllocationInfo = &Info;

    Hr = Dev->KTCallbacks.pfnAllocateCb(Dev->hRTDevice.handle, &Alloc);
    if (FAILED(Hr))
        return Hr;

    *OutAlloc = Info.hAllocation;
    if (OutAlignedBytes != NULL)
        *OutAlignedBytes = LinearSize;
    return S_OK;
}

static VOID
Ps4DeallocateStandalone(PS4_D3D11_DEVICE *Dev, D3DKMT_HANDLE hAlloc)
{
    D3DDDICB_DEALLOCATE Dealloc;

    if (Dev == NULL || hAlloc == 0 || Dev->KTCallbacks.pfnDeallocateCb == NULL)
        return;

    ZeroMemory(&Dealloc, sizeof(Dealloc));
    Dealloc.hResource = NULL;
    Dealloc.NumAllocations = 1;
    Dealloc.HandleList = &hAlloc;
    (VOID)Dev->KTCallbacks.pfnDeallocateCb(Dev->hRTDevice.handle, &Dealloc);
}

static HRESULT
Ps4LockAllocation(
    PS4_D3D11_DEVICE *Dev,
    D3DKMT_HANDLE hAlloc,
    BOOL ReadOnly,
    BOOL WriteOnly,
    BOOL DoNotWait,
    BOOL IgnoreSync,
    VOID **OutData)
{
    D3DDDICB_LOCK Lock;
    LONGLONG Started;
    HRESULT Hr;

    if (OutData != NULL)
        *OutData = NULL;
    if (Dev == NULL || hAlloc == 0 || Dev->KTCallbacks.pfnLockCb == NULL)
        return E_INVALIDARG;

    ZeroMemory(&Lock, sizeof(Lock));
    Lock.hAllocation = hAlloc;
    Lock.Flags.LockEntire = 1;
    Lock.Flags.ReadOnly = ReadOnly ? 1 : 0;
    Lock.Flags.WriteOnly = WriteOnly ? 1 : 0;
    Lock.Flags.DonotWait = DoNotWait ? 1 : 0;
    Lock.Flags.IgnoreSync = IgnoreSync ? 1 : 0;

    Started = DoNotWait || IgnoreSync ? 0 : Ps4UmdStatsLockBegin();
    Hr = Dev->KTCallbacks.pfnLockCb(Dev->hRTDevice.handle, &Lock);
    Ps4UmdStatsLockEnd(Started);
    if (FAILED(Hr) && IgnoreSync)
    {
        Lock.Flags.IgnoreSync = 0;
        Hr = Dev->KTCallbacks.pfnLockCb(Dev->hRTDevice.handle, &Lock);
    }
    if (SUCCEEDED(Hr) && OutData != NULL)
        *OutData = Lock.pData;
    return Hr;
}

static VOID
Ps4UnlockAllocation(PS4_D3D11_DEVICE *Dev, D3DKMT_HANDLE hAlloc)
{
    D3DDDICB_UNLOCK Unlock;

    if (Dev == NULL || hAlloc == 0 || Dev->KTCallbacks.pfnUnlockCb == NULL)
        return;

    ZeroMemory(&Unlock, sizeof(Unlock));
    Unlock.NumAllocations = 1;
    Unlock.phAllocations = &hAlloc;
    (VOID)Dev->KTCallbacks.pfnUnlockCb(Dev->hRTDevice.handle, &Unlock);
}

static UINT
Ps4AddAllocationRef(PS4_D3D11_DEVICE *Dev, D3DKMT_HANDLE hAlloc, BOOL IsWrite)
{
    USHORT *Head = &Dev->AllocationHeads[(UINT)(hAlloc * 2654435769U) >> 24];
    UINT i;

    if (Dev->AllocationCount == 0)
        ZeroMemory(Dev->AllocationHeads, sizeof(Dev->AllocationHeads));
    for (i = *Head; i != 0; i = Dev->AllocationNext[i - 1U])
    {
        if (Dev->pAllocationList[i - 1U].hAllocation == hAlloc)
        {
            if (IsWrite)
                Dev->pAllocationList[i - 1U].WriteOperation = 1;
            return i - 1U;
        }
    }

    i = Dev->AllocationCount++;
    /* An entry without a link is only listed again if the command uses it again. */
    if (i < RTL_NUMBER_OF(Dev->AllocationNext))
    {
        Dev->AllocationNext[i] = *Head;
        *Head = (USHORT)(i + 1U);
    }
    ZeroMemory(&Dev->pAllocationList[i], sizeof(Dev->pAllocationList[i]));
    Dev->pAllocationList[i].hAllocation = hAlloc;
    Dev->pAllocationList[i].WriteOperation = IsWrite ? 1 : 0;
    return i;
}

static VOID
Ps4AddPatchAddr(
    PS4_D3D11_DEVICE *Dev,
    UINT CmdBaseOffset,
    UINT FieldOffset,
    D3DKMT_HANDLE hAlloc,
    UINT AllocOffset,
    BOOL IsWrite)
{
    UINT AllocIndex;
    D3DDDI_PATCHLOCATIONLIST *Patch;

    if (hAlloc == 0)
        return;

    AllocIndex = Ps4AddAllocationRef(Dev, hAlloc, IsWrite);
    Patch = &Dev->pPatchLocationList[Dev->PatchLocationCount++];
    ZeroMemory(Patch, sizeof(*Patch));
    Patch->AllocationIndex = AllocIndex;
    Patch->AllocationOffset = AllocOffset;
    Patch->PatchOffset = CmdBaseOffset + FieldOffset;
}

static VOID
Ps4MarkResourceQueued(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res)
{
    if (Res == NULL)
        return;
    if (Res->LastQueuedBatch != Dev->CurrentBatch)
        Dev->QueuedBytes += Res->TotalAllocBytes;
    Res->LastQueuedBatch = Dev->CurrentBatch;
    if (Res->DynamicRingEnabled && Res->DynamicSlotIndex < Res->DynamicSlotCount)
        Res->DynamicRing[Res->DynamicSlotIndex].LastQueuedBatch = Dev->CurrentBatch;
}

static VOID
Ps4TrimQueryPages(PS4_D3D11_QUERY_STREAM *Stream)
{
    PS4_D3D11_QUERY_PAGE **Link = &Stream->Head;
    PS4_D3D11_QUERY_PAGE *Tail = NULL;

    while (*Link != NULL)
    {
        PS4_D3D11_QUERY_PAGE *Page = *Link;
        const PS4_D3D11_QUERY *Query;

        for (Query = Stream->Queries; Query != NULL; Query = Query->NextSampleQuery)
        {
            UINT64 QueryEnd = Query->Active ? Stream->Samples : Query->EndSample;
            if (Query->FirstSample < QueryEnd &&
                Query->FirstSample < Page->FirstSample + Page->Count &&
                Page->FirstSample < QueryEnd)
            {
                break;
            }
        }

        if (Query == NULL)
        {
            /* A normal WDDM deallocation can wait for unrelated GPU work. */
            *Link = Page->Next;
            Page->Next = Stream->Spare;
            Stream->Spare = Page;
        }
        else
        {
            Tail = Page;
            Link = &Page->Next;
        }
    }
    Stream->Tail = Tail;
}

static VOID
Ps4FailQueryPages(PS4_D3D11_QUERY_STREAM *Stream, UINT64 Batch, HRESULT Error)
{
    PS4_D3D11_QUERY_PAGE *Page;

    for (Page = Stream->Head; Page != NULL; Page = Page->Next)
        if (Page->Batch == Batch)
            Page->Error = Error;
}
static HRESULT
Ps4AcquireEventBatch(PS4_D3D11_DEVICE *Dev, PS4_D3D11_EVENT_BATCH **OutBatch)
{
    PS4_D3D11_EVENT_BATCH *Batch = Dev->SpareEventBatches;
    HRESULT Hr;

    *OutBatch = NULL;
    if (Batch != NULL)
        Dev->SpareEventBatches = Batch->Next;
    else
    {
        Batch = Ps4Alloc(sizeof(*Batch));
        if (Batch == NULL)
            return E_OUTOFMEMORY;
        Hr = Ps4AllocateStandaloneLinear(Dev, PS4_D3D11_PAGE_SIZE, &Batch->Allocation, NULL);
        if (FAILED(Hr))
        {
            Ps4Free(Batch);
            return Hr;
        }
    }
    Batch->Next = NULL;
    Batch->References = 1;
    Batch->Error = S_OK;
    *OutBatch = Batch;
    return S_OK;
}

static VOID
Ps4ReleaseEventBatch(PS4_D3D11_DEVICE *Dev, PS4_D3D11_EVENT_BATCH *Batch)
{
    if (Batch != NULL && --Batch->References == 0)
    {
        Batch->Next = Dev->SpareEventBatches;
        Dev->SpareEventBatches = Batch;
    }
}

static HRESULT
Ps4FlushCommandBuffer(PS4_D3D11_DEVICE *Dev)
{
    D3DDDICB_RENDER Render;
    PS4_D3D11_EVENT_BATCH *Batch;
    HRESULT FenceHr = S_OK;
    LONGLONG Started;
    HRESULT Hr;

    if (Dev == NULL || Dev->hContext == NULL || Dev->CommandOffset == 0)
        return S_OK;

    /* dxgkrnl stamps the submission fence on the write allocation. Never
     * stamp a later fence onto a batch still referenced by an EVENT query. */
    Batch = Dev->QueuedEventBatch;
    Dev->QueuedEventBatch = NULL;
    if (Batch == NULL)
    {
        if (Dev->LastEventBatch != NULL && Dev->LastEventBatch->References == 1)
        {
            Batch = Dev->LastEventBatch;
            Dev->LastEventBatch = NULL;
        }
        else
            FenceHr = Ps4AcquireEventBatch(Dev, &Batch);
    }
    if (Batch != NULL)
    {
        if (Dev->AllocationCount < Dev->AllocationListSize)
            (VOID)Ps4AddAllocationRef(Dev, Batch->Allocation, TRUE);
        else
            FenceHr = E_FAIL;
    }
    if (FAILED(FenceHr))
        OutputDebugStringA("ps4d3d11: cannot track submission for EVENT queries\n");

    ZeroMemory(&Render, sizeof(Render));
    Render.CommandLength = Dev->CommandOffset;
    Render.CommandOffset = 0;
    Render.NumAllocations = Dev->AllocationCount;
    Render.NumPatchLocations = Dev->PatchLocationCount;
    Render.hContext = Dev->hContext;

    Started = Ps4UmdStatsLockBegin();
    Hr = Dev->KTCallbacks.pfnRenderCb(Dev->hRTDevice.handle, &Render);
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_SUBMIT_MICROSECONDS, Started);
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSHES, 1);
    if (Dev->SoBatchQueued && FAILED(Hr))
        Dev->SoWriteError = Hr;
    Dev->SoBatchQueued = FALSE;
    if (SUCCEEDED(Hr))
    {
        Dev->pCommandBuffer = (BYTE *)Render.pNewCommandBuffer;
        Dev->CommandBufferSize = Render.NewCommandBufferSize;
        Dev->pAllocationList = Render.pNewAllocationList;
        Dev->AllocationListSize = Render.NewAllocationListSize;
        Dev->pPatchLocationList = Render.pNewPatchLocationList;
        Dev->PatchLocationListSize = Render.NewPatchLocationListSize;
    }
    else
    {
        Ps4FailQueryPages(&Dev->Occlusion, Dev->CurrentBatch, Hr);
        Ps4FailQueryPages(&Dev->PipelineStats, Dev->CurrentBatch, Hr);
        Ps4FailQueryPages(&Dev->Timestamps, Dev->CurrentBatch, Hr);
        Ps4FailQueryPages(&Dev->SoStats, Dev->CurrentBatch, Hr);
        if (++Dev->HtileEpoch == 0U) /* The lost records may have written depth or HTILE. */
            Dev->HtileEpoch = 1U;
        Ps4SetError(Dev, Hr);
    }

    Dev->LastEventError = FAILED(Hr) ? Hr : FenceHr;
    if (Batch != NULL)
        Batch->Error = Dev->LastEventError;
    Ps4ReleaseEventBatch(Dev, Dev->LastEventBatch);
    Dev->LastEventBatch = Batch;

    Dev->CommandOffset = 0;
    Dev->AllocationCount = 0;
    Dev->PatchLocationCount = 0;
    Dev->QueuedBytes = 0;
    Dev->CurrentBatch++;
    return Hr;
}

static HRESULT
Ps4EnsurePointGsRing(PS4_D3D11_DEVICE *Dev, const PS4_GCN_POINT_GS_LAYOUT *Layout,
                    ULONG *OutRingBytes)
{
    ULONG EsGsBytes, GsVsBytes, TotalBytes;
    D3DKMT_HANDLE NewAllocation = 0;
    UINT AlignedBytes = 0;
    HRESULT Hr;

    if (Dev == NULL || Layout == NULL ||
        !Ps4WddmGeometryGsRingSizes(Layout->InputVertices, Layout->EsItemDwords,
                                    Layout->GsVertexDwords, Layout->MaxVertices,
                                    &EsGsBytes, &GsVsBytes, &TotalBytes))
        return E_INVALIDARG;
    if (OutRingBytes != NULL)
        *OutRingBytes = TotalBytes;
    if (Dev->hPointGsRing != 0 && Dev->PointGsRingBytes >= TotalBytes)
        return S_OK;
    if (Dev->CommandOffset != 0)
    {
        Hr = Ps4FlushCommandBuffer(Dev);
        if (FAILED(Hr))
            return Hr;
    }
    Hr = Ps4AllocateStandaloneLinear(Dev, TotalBytes, &NewAllocation, &AlignedBytes);
    if (FAILED(Hr))
        return Hr;
    Ps4DeallocateStandalone(Dev, Dev->hPointGsRing);
    Dev->hPointGsRing = NewAllocation;
    Dev->PointGsRingBytes = AlignedBytes;
    Dev->PointGsRingBatch = 0;
    return S_OK;
}

static BOOL
Ps4EnsureCommandSpace(
    PS4_D3D11_DEVICE *Dev,
    UINT CmdBytes,
    UINT MaxAllocs,
    UINT MaxPatches)
{
    UINT Bytes, Allocations, Patches;

    if (Dev == NULL || Dev->pCommandBuffer == NULL)
        return FALSE;

    Bytes = Dev->CommandBufferSize;
    Allocations = Dev->AllocationListSize;
    Patches = Dev->PatchLocationListSize;
    if (Dev->QueuedBytes > PS4_D3D11_LARGE_BATCH_BYTES)
    {
        Bytes = min(Bytes, SOFTGPU_CONTEXT_COMMAND_BYTES);
        Allocations = min(Allocations, SOFTGPU_CONTEXT_ALLOCATIONS);
        Patches = min(Patches, SOFTGPU_CONTEXT_PATCHES);
    }

    /* Always reserve one allocation slot for the EVENT fence on flush. */
    if (Dev->CommandOffset + CmdBytes > Bytes ||
        Dev->AllocationCount + MaxAllocs + 1U > Allocations ||
        Dev->PatchLocationCount + MaxPatches > Patches)
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_FULL, Dev->CommandOffset != 0);
        if (FAILED(Ps4FlushCommandBuffer(Dev)))
            return FALSE;
    }

    if (Dev->pCommandBuffer == NULL ||
        CmdBytes > Dev->CommandBufferSize ||
        MaxAllocs + 1U > Dev->AllocationListSize ||
        MaxPatches > Dev->PatchLocationListSize)
    {
        return FALSE;
    }

    return TRUE;
}

/* Reason is the PS4_UMD_STAT_FLUSH_* counter of the caller. */
static HRESULT
Ps4FlushIfResourceQueued(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, UINT Reason)
{
    if (Dev != NULL && Res != NULL &&
        Dev->CommandOffset > 0 &&
        Res->LastQueuedBatch == Dev->CurrentBatch)
    {
        Ps4UmdStatsAdd(Reason, 1);
        return Ps4FlushCommandBuffer(Dev);
    }
    return S_OK;
}

static VOID
Ps4InitCmdHeader(PS4_WDDM_3D_CMD *Cmd, ULONG Op)
{
    ZeroMemory(Cmd, sizeof(*Cmd));
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION |
        ((Op == PS4_3D_OP_DRAW || Op == PS4_3D_OP_DISPATCH)
         ? PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS : 0UL);
    Cmd->Op = Op;
    Cmd->Size = sizeof(*Cmd);
}

/* ============================================================================
 * Shader Compilation & Variant Caching
 * ============================================================================ */

static VOID
Ps4ExpandBc123Blocks(BYTE *Dst, UINT DstPitch, UINT DstX, UINT DstY,
                   UINT Width, UINT Height, const BYTE *Src, UINT SrcPitch,
                   UINT BlocksX, UINT BlocksY, PS4_3D_FORMAT Format)
{
    UINT By, Bx;

    for (By = 0; By < BlocksY; ++By)
    {
        const BYTE *BlockRow = Src + (SIZE_T)By * SrcPitch;
        for (Bx = 0; Bx < BlocksX; ++Bx)
        {
            UINT BlockBytes = Format == PS4_3D_FMT_BC1_UNORM ||
                              Format == PS4_3D_FMT_BC1_SRGB ? 8U : 16U;
            const BYTE *Block = BlockRow + (SIZE_T)Bx * BlockBytes;
            const BYTE *Color = Block + (BlockBytes - 8U);
            ULONG C0 = Color[0] | ((ULONG)Color[1] << 8);
            ULONG C1 = Color[2] | ((ULONG)Color[3] << 8);
            ULONG Indices = Color[4] | ((ULONG)Color[5] << 8) |
                            ((ULONG)Color[6] << 16) | ((ULONG)Color[7] << 24);
            ULONG Alpha[8] = {255U, 255U, 255U, 255U, 255U, 255U, 255U, 255U};
            ULONG PixelAlpha[16];
            ULONG Palette[4][4], i;

#define BC5(C) ((((C) >> 11) & 31U) * 255U + 15U) / 31U
#define BC6(C) ((((C) >> 5) & 63U) * 255U + 31U) / 63U
            Palette[0][0] = BC5(C0);
            Palette[0][1] = BC6(C0);
            Palette[0][2] = ((((C0) & 31U) * 255U + 15U) / 31U);
            Palette[0][3] = 255U;
            Palette[1][0] = BC5(C1);
            Palette[1][1] = BC6(C1);
            Palette[1][2] = ((((C1) & 31U) * 255U + 15U) / 31U);
            Palette[1][3] = 255U;
            if (C0 > C1 || BlockBytes == 16U)
            {
                for (i = 0; i < 3U; ++i)
                {
                    Palette[2][i] = (2U * Palette[0][i] + Palette[1][i] + 1U) / 3U;
                    Palette[3][i] = (Palette[0][i] + 2U * Palette[1][i] + 1U) / 3U;
                }
                Palette[2][3] = Palette[3][3] = 255U;
            }
            else
            {
                for (i = 0; i < 3U; ++i)
                    Palette[2][i] = (Palette[0][i] + Palette[1][i]) / 2U;
                Palette[2][3] = 255U;
                for (i = 0; i < 4U; ++i)
                    Palette[3][i] = 0U;
            }
#undef BC5
#undef BC6
            if (BlockBytes == 16U)
            {
                if (Format == PS4_3D_FMT_BC2_UNORM || Format == PS4_3D_FMT_BC2_SRGB)
                {
                    for (i = 0; i < 8U; ++i)
                    {
                        PixelAlpha[i * 2U] = (Block[i] & 0xFU) * 17U;
                        PixelAlpha[i * 2U + 1U] = (Block[i] >> 4) * 17U;
                    }
                }
                else
                {
                    ULONG A0 = Block[0], A1 = Block[1];
                    ULONGLONG Bits = 0ULL;
                    for (i = 0; i < 6U; ++i)
                        Bits |= (ULONGLONG)Block[2U + i] << (i * 8U);
                    Alpha[0] = A0;
                    Alpha[1] = A1;
                    if (A0 > A1)
                    {
                        Alpha[2] = (6U * A0 + A1) / 7U;
                        Alpha[3] = (5U * A0 + 2U * A1) / 7U;
                        Alpha[4] = (4U * A0 + 3U * A1) / 7U;
                        Alpha[5] = (3U * A0 + 4U * A1) / 7U;
                        Alpha[6] = (2U * A0 + 5U * A1) / 7U;
                        Alpha[7] = (A0 + 6U * A1) / 7U;
                    }
                    else
                    {
                        Alpha[2] = (4U * A0 + A1) / 5U;
                        Alpha[3] = (3U * A0 + 2U * A1) / 5U;
                        Alpha[4] = (2U * A0 + 3U * A1) / 5U;
                        Alpha[5] = (A0 + 4U * A1) / 5U;
                        Alpha[6] = 0U;
                        Alpha[7] = 255U;
                    }
                    for (i = 0; i < 16U; ++i)
                        PixelAlpha[i] = Alpha[(Bits >> (i * 3U)) & 7ULL];
                }
            }

            for (UINT Y = 0; Y < 4U; ++Y)
            {
                UINT Py = DstY + By * 4U + Y;
                if (Py >= Height)
                    continue;
                for (UINT X = 0; X < 4U; ++X)
                {
                    UINT Px = DstX + Bx * 4U + X;
                    UINT Index = (Indices >> (2U * (Y * 4U + X))) & 3U;
                    UINT PixelIndex = Y * 4U + X;
                    BYTE *Pixel;
                    UINT R, G, B, A;
                    if (Px >= Width)
                        continue;
                    Pixel = Dst + (SIZE_T)Py * DstPitch + (SIZE_T)Px * 4U;
                    R = Palette[Index][0];
                    G = Palette[Index][1];
                    B = Palette[Index][2];
                    A = BlockBytes == 16U
                        ? PixelAlpha[PixelIndex]
                        : Palette[Index][3];
                    *(ULONG *)Pixel = R | (G << 8) | (B << 16) | (A << 24);
                }
            }
        }
    }
}

static VOID
Ps4DestroyShaderVariant(PS4_D3D11_DEVICE *Dev, PS4_D3D11_SHADER_VARIANT *Var)
{
    if (Var == NULL)
        return;

    if (Dev != NULL)
        ++Dev->LinkEpoch;
    if (Var->hCodeAllocation != 0)
    {
        if (Dev != NULL && Dev->CommandOffset > 0 && Var->LastQueuedBatch == Dev->CurrentBatch)
        {
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DESTROY, 1);
            (VOID)Ps4FlushCommandBuffer(Dev);
        }
        Ps4DeallocateStandalone(Dev, Var->hCodeAllocation);
        Var->hCodeAllocation = 0;
    }
    Var->Valid = FALSE;
}

/* Whether a mapped stage needs a table of its own. The V# of the scratch ring is in the table. */
static BOOL
Ps4VariantUsesDescriptors(const PS4_D3D11_SHADER_VARIANT *Var)
{
    UINT i;

    if (Var->ScratchBytesPerWave != 0U)
        return TRUE;
    for (i = 0; i < ARRAYSIZE(Var->CbSlots); ++i)
        if (Var->CbSlots[i] != PS4_GCN_UNUSED_BINDING)
            return TRUE;
    for (i = 0; i < ARRAYSIZE(Var->SrvSlots); ++i)
        if (Var->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            return TRUE;
    for (i = 0; i < ARRAYSIZE(Var->SamplerSlots); ++i)
        if (Var->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
            return TRUE;
    return FALSE;
}

/* Table slots 16..127 have no place in the fixed record. */
static BOOL
Ps4UsesExtSrvSlots(const UCHAR *SrvSlots)
{
    UINT64 Slots;
    UINT i;

    for (i = PS4_3D_SRV_BASE_SLOTS; i < PS4_3D_SRV_SLOTS; i += sizeof(Slots))
    {
        memcpy(&Slots, &SrvSlots[i], sizeof(Slots));
        if (Slots != ~0ULL)
            return TRUE;
    }
    return FALSE;
}

/* Without the extension a shader with more than 16 SRVs fails at creation. */
static BOOL
Ps4SrvSlotsSupported(const PS4_D3D11_DEVICE *Dev, const PS4_GCN_PROGRAM *Prog)
{
    if (Dev->HasExperimentalSrvExt || !Ps4UsesExtSrvSlots(Prog->SrvSlots))
        return TRUE;
    OutputDebugStringA("ps4d3d11: shader has more than 16 SRVs\n");
    return FALSE;
}

static HRESULT
Ps4InstallShaderProgram(
    PS4_D3D11_DEVICE *Dev,
    const PS4_GCN_PROGRAM *Prog,
    const PS4_GCN_INPUT_ELEMENT *Elems,
    UINT ElemCount,
    UINT64 LayoutHash,
    UINT64 CompileOptions,
    BOOL SeparateSrvs,
    const PS4_GCN_PS_LANES *PsLanes,
    PS4_D3D11_SHADER_VARIANT *OutVar)
{
    D3DKMT_HANDLE hAlloc = 0;
    UINT AllocBytes = 0;
    VOID *Mapped = NULL;
    HRESULT Hr;

    if (Prog == NULL || Prog->Code == NULL || Prog->CodeBytes == 0)
        return E_FAIL;
    if (Prog->ScratchBytesPerWave != 0U && !Dev->HasShaderScratch)
    {
        OutputDebugStringA("ps4d3d11: shader needs scratch memory\n");
        return E_NOTIMPL;
    }

    Hr = Ps4AllocateStandaloneLinear(
        Dev,
        Ps4AlignUpU32(Prog->CodeBytes, PS4_D3D11_SURFACE_ALIGN),
        &hAlloc,
        &AllocBytes);
    if (FAILED(Hr))
        return Hr;

    Hr = Ps4LockAllocation(Dev, hAlloc, FALSE, TRUE, FALSE, FALSE, &Mapped);
    if (FAILED(Hr) || Mapped == NULL)
    {
        Ps4DeallocateStandalone(Dev, hAlloc);
        return FAILED(Hr) ? Hr : E_FAIL;
    }

    memcpy(Mapped, Prog->Code, Prog->CodeBytes);
    Ps4UnlockAllocation(Dev, hAlloc);

    Ps4DestroyShaderVariant(Dev, OutVar);
    ZeroMemory(OutVar, sizeof(*OutVar));
    OutVar->Valid = TRUE;
    OutVar->LayoutHash = LayoutHash;
    OutVar->CompileOptions = CompileOptions;
    OutVar->SeparateSrvs = SeparateSrvs;
    if (PsLanes != NULL)
        OutVar->PsLanes = *PsLanes;
    OutVar->ElementCount = (ElemCount <= PS4_GCN_MAX_INPUT_ELEMENTS) ? ElemCount : PS4_GCN_MAX_INPUT_ELEMENTS;
    if (OutVar->ElementCount > 0 && Elems != NULL)
        memcpy(OutVar->Elements, Elems, OutVar->ElementCount * sizeof(*Elems));
    OutVar->hCodeAllocation = hAlloc;
    OutVar->CodeAllocBytes = AllocBytes;
    OutVar->CodeSizeBytes = Prog->CodeBytes;
    OutVar->PgmRsrc1 = Prog->PgmRsrc1;
    OutVar->PgmRsrc2 = Prog->PgmRsrc2;
    OutVar->ScratchBytesPerWave = Prog->ScratchBytesPerWave;
    OutVar->ParamCount = Prog->ParamCount;
    OutVar->PsInputEna = Prog->PsInputEna;
    OutVar->IteratesSamples = Prog->IteratesSamples;
    OutVar->ExportsSampleMask = Prog->ExportsSampleMask;
    OutVar->VsDistanceMasks = Prog->VsDistanceMasks;
    memcpy(OutVar->PsInputCntl, Prog->PsInputCntl, sizeof(OutVar->PsInputCntl));
    memcpy(OutVar->ParamRegMap, Prog->ParamRegMap, sizeof(OutVar->ParamRegMap));
    C_ASSERT(PS4_GCN_PHYSICAL_CBS == PS4_3D_MAX_VS_CBS);
    C_ASSERT(PS4_GCN_PHYSICAL_CBS == PS4_3D_MAX_PS_CBS);
    C_ASSERT(PS4_GCN_BASE_SRVS == PS4_3D_MAX_PS_SRVS);
    C_ASSERT(PS4_GCN_PHYSICAL_SRVS == PS4_3D_SRV_SLOTS);
    C_ASSERT(PS4_GCN_PHYSICAL_SAMPLERS == PS4_3D_MAX_PS_SAMPLERS);
    memcpy(OutVar->CbSlots, Prog->CbSlots, sizeof(OutVar->CbSlots));
    memcpy(OutVar->SrvSlots, Prog->SrvSlots, sizeof(OutVar->SrvSlots));
    memcpy(OutVar->TextureSrvDims, Prog->TextureSrvDims, sizeof(OutVar->TextureSrvDims));
    memcpy(OutVar->SamplerSlots, Prog->SamplerSlots, sizeof(OutVar->SamplerSlots));
    OutVar->UsesKill = Prog->UsesKill;
    OutVar->UsesVolumeMipLoads = Prog->UsesVolumeMipLoads;
    OutVar->UsedUavCounterMask = Prog->UsedUavCounterMask;
    OutVar->UsedUavMask = Prog->UsedUavMask;
    memcpy(OutVar->PsUavs, Prog->PsUavs, sizeof(OutVar->PsUavs));
    OutVar->UsesDepthOut = Prog->UsesDepthOut;
    OutVar->ForceEarlyDepthStencil = Prog->ForceEarlyDepthStencil;
    OutVar->ColorOutputMask = Prog->ColorOutputMask;
    if ((Prog->ColorOutputMask & 1U) &&
        (CompileOptions & (PS4_GCN_COMPILE_MRT | PS4_GCN_COMPILE_FP16_MRT0)) == PS4_GCN_COMPILE_FP16_MRT0)
        OutVar->Mrt0Export = PS4_3D_PS_EXPORT_FP16_ABGR;
    OutVar->UsesInstanceId = Prog->UsesInstanceId;
    memcpy(OutVar->ThreadGroupSize, Prog->ThreadGroupSize, sizeof(OutVar->ThreadGroupSize));
    OutVar->LdsBytes = Prog->LdsBytes;
    return S_OK;
}

/* One line that says which shader the driver cannot use, and why. */
static VOID
Ps4LogShaderError(const PS4_D3D11_SHADER *Shader, const CHAR *Message)
{
    static const CHAR *const Stages[] = {"PS", "VS", "CS", "GS", "ES", "GS copy VS", "HS", "DS", "LS"};
    CHAR Line[384];

    C_ASSERT(ARRAYSIZE(Stages) == PS4_GCN_STAGE_LS + 1);
    _snprintf(Line, sizeof(Line) - 1, "ps4d3d11: %s of %u DWORDs, %u interface slots: %s\n",
              Stages[Shader->Stage], Shader->CodeDwords, Shader->InterfaceCount, Message);
    Line[sizeof(Line) - 1] = 0;
    OutputDebugStringA(Line);
}

static HRESULT
Ps4CompileShaderVariantInternal(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Shader,
    const PS4_GCN_INPUT_ELEMENT *Elems,
    UINT ElemCount,
    UINT64 LayoutHash,
    UINT64 CompileOptions,
    BOOL SeparateSrvs,
    const PS4_GCN_PS_LANES *PsLanes,
    const PS4_D3D11_SHADER *So,
    UINT SoSlots,
    PS4_D3D11_SHADER_VARIANT *OutVar)
{
    PS4_GCN_PROGRAM Prog;
    HRESULT Hr;
    int CompileRes;
    UINT64 Options = CompileOptions | (Dev->HasHardwareResourceMinLod ? PS4_GCN_COMPILE_RESOURCE_MINLOD : 0U);

    ZeroMemory(&Prog, sizeof(Prog));
    memset(Prog.ParamRegMap, 0xFF, sizeof(Prog.ParamRegMap));
    if (So != NULL && Shader->InterfaceCount != 0U)
    {
        Ps4LogShaderError(Shader, "no class linkage with stream output");
        return E_NOTIMPL;
    }
    if (So != NULL)
    {
        CompileRes = Ps4GcnCompileDxbcVsSoSlots(Shader->CodeCopy, Shader->CodeDwords,
            Shader->InputSig, Shader->InputSigCount, Shader->OutputSig, Shader->OutputSigCount,
            Elems, ElemCount, So->SoEntries, So->SoEntryCount, So->SoStrideBytes,
            SoSlots, &Prog);
    }
    else if (Shader->InterfaceCount != 0U)
    {
        if (!Shader->InterfacesBound || SeparateSrvs)
        {
            Ps4LogShaderError(Shader, SeparateSrvs ? "no class linkage with an SRV table for the VS" :
                                                     "no class instances are bound");
            return E_NOTIMPL;
        }
        CompileRes = Ps4GcnCompileDxbcLinked(
            Shader->CodeCopy, Shader->CodeDwords,
            Shader->InputSigCount ? Shader->InputSig : NULL, Shader->InputSigCount,
            Shader->OutputSigCount ? Shader->OutputSig : NULL, Shader->OutputSigCount,
            (ElemCount > 0) ? Elems : NULL, ElemCount, Options,
            Shader->InterfaceTableIds, Shader->InterfaceCount,
            Shader->InterfacePointerData, Shader->InterfaceCount,
            PsLanes, &Prog);
    }
    else if (PsLanes != NULL)
        CompileRes = Ps4GcnCompileDxbcPsWithLanes(
            Shader->CodeCopy, Shader->CodeDwords,
            Shader->InputSig, Shader->InputSigCount, Shader->OutputSig, Shader->OutputSigCount,
            Options, PsLanes, &Prog);
    else
        CompileRes = Ps4GcnCompileDxbcWithVsSrvTable(
            Shader->CodeCopy,
            Shader->CodeDwords,
            Shader->InputSigCount ? Shader->InputSig : NULL,
            Shader->InputSigCount,
            Shader->OutputSigCount ? Shader->OutputSig : NULL,
            Shader->OutputSigCount,
            (ElemCount > 0) ? Elems : NULL,
            ElemCount,
            Options,
            SeparateSrvs ? PS4_3D_VS_SRV_TABLE_OFFSET : 0U,
            &Prog);
    if (CompileRes != 0 || Prog.Code == NULL || Prog.CodeBytes == 0 ||
        !Ps4SrvSlotsSupported(Dev, &Prog))
    {
        Ps4DumpFailedDxbc(Shader, CompileOptions, &Prog);
        if (Prog.ErrorMsg[0])
            Ps4LogShaderError(Shader, Prog.ErrorMsg);
        Ps4GcnFreeProgram(&Prog);
        return Shader->InterfaceCount != 0U ? E_NOTIMPL : E_FAIL;
    }

    Hr = Ps4InstallShaderProgram(Dev, &Prog, Elems, ElemCount, LayoutHash, CompileOptions,
                                 SeparateSrvs, PsLanes, OutVar);
    Ps4GcnFreeProgram(&Prog);
    return Hr;
}

static HRESULT
Ps4CompileShaderVariant(
    PS4_D3D11_DEVICE *Dev, PS4_D3D11_SHADER *Shader, const PS4_GCN_INPUT_ELEMENT *Elems,
    UINT ElemCount, UINT64 LayoutHash, UINT64 CompileOptions, BOOL SeparateSrvs,
    const PS4_GCN_PS_LANES *PsLanes, PS4_D3D11_SHADER_VARIANT *OutVar)
{
    return Ps4CompileShaderVariantInternal(Dev, Shader, Elems, ElemCount, LayoutHash, CompileOptions,
                                          SeparateSrvs, PsLanes, NULL, 0, OutVar);
}

static HRESULT
Ps4CompilePointEsVariant(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Vs,
    const PS4_D3D11_ELEMENT_LAYOUT *Layout,
    UINT64 Options,
    PS4_D3D11_SHADER_VARIANT *OutVar)
{
    PS4_GCN_PROGRAM Prog;
    const PS4_GCN_INPUT_ELEMENT *Elems = Layout ? Layout->Elements : NULL;
    UINT ElemCount = Layout ? Layout->NumElements : 0U;
    HRESULT Hr;

    if (Dev == NULL || Vs == NULL || Dev->Gs == NULL || !Dev->Gs->IsSupportedStage ||
        (!Dev->Gs->IsSoGeometry && Dev->Gs->SoEntries != NULL))
        return E_NOTIMPL;

    ZeroMemory(&Prog, sizeof(Prog));
    if (Ps4GcnCompileDxbcPointEs(Vs->CodeCopy, Vs->CodeDwords, Elems, ElemCount, Options,
                                  &Dev->Gs->PointGsLayout, PS4_GCN_VS_SO_DESC_OFFSET, &Prog) != 0)
    {
        Ps4DumpFailedDxbc(Vs, Options, &Prog);
        Ps4GcnFreeProgram(&Prog);
        return E_NOTIMPL;
    }
    Hr = Ps4InstallShaderProgram(Dev, &Prog, Elems, ElemCount,
                                 Layout ? Layout->LayoutHash : 0ULL,
                                 Options, FALSE, NULL, OutVar);
    if (SUCCEEDED(Hr))
    {
        OutVar->LinkStage = PS4_GCN_STAGE_ES;
        OutVar->LinkLayoutHash = Ps4HashLinkLayout(&Dev->Gs->PointGsLayout, sizeof(Dev->Gs->PointGsLayout));
    }
    Ps4GcnFreeProgram(&Prog);
    return Hr;
}

typedef struct _PS4_D3D11_VERTEX_STREAM
{
    PS4_D3D11_RESOURCE *Resource;
    UINT Stride;
    UINT Offset;
} PS4_D3D11_VERTEX_STREAM;

static HRESULT
Ps4ResolveVertexStreams(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_ELEMENT_LAYOUT **Layout,
    PS4_D3D11_ELEMENT_LAYOUT *Remapped,
    PS4_D3D11_VERTEX_STREAM Streams[PS4_3D_MAX_WDDM_VBS])
{
    const PS4_D3D11_ELEMENT_LAYOUT *Source = Dev->InputLayout;
    UINT Count = Dev->Vs->HasVertexInputs && Source != NULL ? Source->NumElements : 0;
    UINT StreamCount = 0;
    UINT i;

    *Layout = Source;
    for (i = 0; i < Count; ++i)
    {
        if (Source->Elements[i].InputSlot >= PS4_3D_MAX_WDDM_VBS)
            break;
    }
    if (i == Count)
    {
        for (i = 0; i < PS4_3D_MAX_WDDM_VBS; ++i)
        {
            Streams[i].Resource = Dev->VertexBuffers[i];
            Streams[i].Stride = Dev->VertexStrides[i];
            Streams[i].Offset = Dev->VertexOffsets[i];
        }
        return S_OK;
    }

    /* ANGLE can bind each attribute separately, even when several attributes
     * share a buffer and stride. Fold these slots into one P43D descriptor. */
    Remapped->NumElements = Count;
    for (i = 0; i < Count; ++i)
    {
        PS4_GCN_INPUT_ELEMENT *Element = &Remapped->Elements[i];
        PS4_D3D11_VERTEX_STREAM Stream;
        UINT Slot = Source->Elements[i].InputSlot;
        UINT j;

        if (Slot >= PS4_D3D11_MAX_VBS)
            return E_INVALIDARG;
        Stream.Resource = Dev->VertexBuffers[Slot];
        Stream.Stride = Dev->VertexStrides[Slot];
        Stream.Offset = Dev->VertexOffsets[Slot];
        if (Stream.Resource == NULL || Stream.Resource->hAllocation == 0 ||
            Stream.Offset >= Stream.Resource->TotalAllocBytes)
        {
            Stream.Resource = NULL;
            Stream.Stride = 0;
            Stream.Offset = 0;
        }
        for (j = 0; j < StreamCount; ++j)
        {
            if (Streams[j].Resource == Stream.Resource && Streams[j].Stride == Stream.Stride)
                break;
        }
        if (j == StreamCount)
        {
            if (StreamCount == PS4_3D_MAX_WDDM_VBS)
                return E_NOTIMPL;
            Streams[StreamCount++] = Stream;
        }
        else if (Stream.Offset < Streams[j].Offset)
            Streams[j].Offset = Stream.Offset;

        *Element = Source->Elements[i];
        Element->InputSlot = j;
    }

    for (i = 0; i < Count; ++i)
    {
        PS4_GCN_INPUT_ELEMENT *Element = &Remapped->Elements[i];
        const PS4_D3D11_VERTEX_STREAM *Stream = &Streams[Element->InputSlot];
        if (Stream->Resource != NULL)
        {
            UINT Delta = Dev->VertexOffsets[Source->Elements[i].InputSlot] - Stream->Offset;
            if (Delta > MAXUINT - Element->AlignedByteOffset)
                return E_INVALIDARG;
            Element->AlignedByteOffset += Delta;
        }
    }

    Remapped->LayoutHash = Ps4HashInputElements(Remapped->Elements, Count);
    *Layout = Remapped;
    return S_OK;
}

/* LinkStage and LinkHash are zero for the plain variants of a shader. */
static PS4_D3D11_SHADER_VARIANT *
Ps4FindShaderVariant(
    PS4_D3D11_SHADER *Shader,
    PS4_GCN_STAGE LinkStage,
    UINT64 LinkHash,
    const PS4_D3D11_ELEMENT_LAYOUT *Layout,
    UINT64 Options,
    BOOL SeparateSrvs)
{
    const UINT64 Hash = Layout ? Layout->LayoutHash : 0;
    const UINT ElemCount = Layout ? Layout->NumElements : 0;
    UINT i;

    for (i = 0; i < PS4_D3D11_VS_CACHE_SIZE; ++i)
    {
        PS4_D3D11_SHADER_VARIANT *Var = &Shader->Variants[i];

        if (Var->Valid && Var->LinkStage == LinkStage && Var->LinkLayoutHash == LinkHash &&
            Var->CompileOptions == Options && Var->SeparateSrvs == SeparateSrvs &&
            Var->LayoutHash == Hash && Var->ElementCount == ElemCount &&
            (ElemCount == 0 || memcmp(Var->Elements, Layout->Elements, ElemCount * sizeof(*Layout->Elements)) == 0))
            return Var;
    }
    return NULL;
}

/* An unused slot, or the next one in turn. */
static PS4_D3D11_SHADER_VARIANT *
Ps4TakeVariantSlot(PS4_D3D11_SHADER *Shader)
{
    PS4_D3D11_SHADER_VARIANT *Slot;
    UINT i;

    for (i = 0; i < PS4_D3D11_VS_CACHE_SIZE; ++i)
        if (!Shader->Variants[i].Valid)
            return &Shader->Variants[i];
    Slot = &Shader->Variants[Shader->NextEvictSlot % PS4_D3D11_VS_CACHE_SIZE];
    Shader->NextEvictSlot = (Shader->NextEvictSlot + 1U) % PS4_D3D11_VS_CACHE_SIZE;
    return Slot;
}

static PS4_D3D11_SHADER_VARIANT *
Ps4ResolveVsVariant(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Vs,
    const PS4_D3D11_ELEMENT_LAYOUT *Layout,
    UINT64 Options,
    BOOL SeparateSrvs)
{
    PS4_D3D11_SHADER_VARIANT *Slot;
    BOOL PointEs;
    UINT64 LinkHash = 0;
    HRESULT Hr;

    if (Vs == NULL || !Vs->IsSupportedStage)
        return NULL;
    PointEs = Dev->Gs != NULL && Dev->Gs->IsSupportedStage &&
              (Dev->Gs->SoEntries == NULL ||
               (Dev->Gs->IsSoGeometry && Dev->Gs->SoRasterizedStream != UINT_MAX));
    if (PointEs)
        LinkHash = Ps4HashLinkLayout(&Dev->Gs->PointGsLayout, sizeof(Dev->Gs->PointGsLayout));
    if (PointEs && ((Options & ~(PS4_GCN_COMPILE_VS_BINDING_MAP | PS4_GCN_COMPILE_VS_BINDING_MASK |
                                 PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS)) != 0 ||
                    SeparateSrvs))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return NULL;
    }

    if (!PointEs && (!Vs->HasVertexInputs || Layout == NULL || Layout->NumElements == 0))
    {
        if (Options == 0 && !SeparateSrvs)
        {
            if (!Vs->DefaultVariant.Valid)
            {
                Hr = Ps4CompileShaderVariant(Dev, Vs, NULL, 0, 0, 0, FALSE, NULL, &Vs->DefaultVariant);
                if (FAILED(Hr))
                {
                    Ps4SetError(Dev, Hr);
                    return NULL;
                }
            }
            return &Vs->DefaultVariant;
        }
        Layout = NULL;
    }

    Slot = Ps4FindShaderVariant(Vs, PointEs ? PS4_GCN_STAGE_ES : (PS4_GCN_STAGE)0, LinkHash,
                                Layout, Options, SeparateSrvs);
    if (Slot != NULL)
        return Slot;
    Slot = Ps4TakeVariantSlot(Vs);
    Hr = PointEs
        ? Ps4CompilePointEsVariant(Dev, Vs, Layout, Options, Slot)
        : Ps4CompileShaderVariant(Dev, Vs, Layout ? Layout->Elements : NULL, Layout ? Layout->NumElements : 0,
                                  Layout ? Layout->LayoutHash : 0, Options, SeparateSrvs, NULL, Slot);
    if (FAILED(Hr))
    {
        Ps4SetError(Dev, Hr);
        return NULL;
    }
    return Slot;
}

/* The programs of a tessellated draw and what its record says about them. */
typedef struct _PS4_TESS_PIPELINE
{
    PS4_D3D11_SHADER_VARIANT *Ls, *Hs, *Ds;
    PS4_GCN_TESS_LAYOUT Layout;
    ULONG Config; /* Ps4WddmTessConfig */
} PS4_TESS_PIPELINE;

/* Leaves out the vertex buffers 4..31, unless the vertex shader reads one. */
static BOOL
Ps4KeepLowStreams(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_ELEMENT_LAYOUT *Layout,
    PS4_D3D11_VERTEX_STREAM Streams[PS4_3D_MAX_WDDM_VBS])
{
    const UINT Count = Dev->Vs->HasVertexInputs && Layout != NULL ? Layout->NumElements : 0;
    UINT i;

    for (i = 0; i < Count; ++i)
        if (Layout->Elements[i].InputSlot >= PS4_3D_MAX_VBS &&
            Streams[Layout->Elements[i].InputSlot].Resource != NULL)
            return FALSE;
    ZeroMemory(&Streams[PS4_3D_MAX_VBS], PS4_3D_EXTENDED_VBS * sizeof(Streams[0]));
    return TRUE;
}

/* Moves the vertex buffers that the vertex shader reads to slots 0..3. If Spilled is not NULL,
 * the rest goes there, for the SRV slots from PS4_GCN_FIRST_VB_SRV; FALSE if that is not
 * possible. Runs after Ps4ResolveVertexStreams, and Layout may already be Remapped. */
static BOOL
Ps4PackLowStreams(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_ELEMENT_LAYOUT **Layout,
    PS4_D3D11_ELEMENT_LAYOUT *Remapped,
    PS4_D3D11_VERTEX_STREAM Streams[PS4_3D_MAX_WDDM_VBS],
    PS4_D3D11_VERTEX_STREAM Spilled[PS4_3D_EXTENDED_VBS],
    UINT *SpilledCount)
{
    PS4_D3D11_VERTEX_STREAM Packed[PS4_3D_MAX_VBS] = {0};
    UCHAR Slots[PS4_3D_MAX_WDDM_VBS];
    UINT Used = 0, i;

    *SpilledCount = 0;
    if (Ps4KeepLowStreams(Dev, *Layout, Streams))
        return TRUE;
    FillMemory(Slots, sizeof(Slots), 0xFF);
    *Remapped = **Layout;
    for (i = 0; i < Remapped->NumElements; ++i)
    {
        UINT *Slot = &Remapped->Elements[i].InputSlot;

        if (Slots[*Slot] == 0xFFU)
        {
            if (Used < PS4_3D_MAX_VBS)
            {
                Packed[Used] = Streams[*Slot];
                Slots[*Slot] = (UCHAR)Used++;
            }
            else
            {
                /* The descriptor of a raw SRV has a whole dword as its base. */
                if (Spilled == NULL || (Streams[*Slot].Offset & 3U) != 0)
                    return FALSE;
                Spilled[*SpilledCount] = Streams[*Slot];
                Slots[*Slot] = (UCHAR)(PS4_GCN_FIRST_VB_SRV + (*SpilledCount)++);
            }
        }
        *Slot = Slots[*Slot];
    }
    Remapped->LayoutHash = Ps4HashInputElements(Remapped->Elements, Remapped->NumElements);
    *Layout = Remapped;
    ZeroMemory(Streams, PS4_3D_MAX_WDDM_VBS * sizeof(Streams[0]));
    memcpy(Streams, Packed, sizeof(Packed));
    return TRUE;
}

/* The draw has a shape that the P43D tessellation records can carry. An incomplete last patch does not
 * draw; *VertexCount is zero when no patch is left. An indirect draw has no count here,
 * and the hardware drops its incomplete patch. */
static HRESULT
Ps4PrepareTessDraw(const PS4_D3D11_DEVICE *Dev, UINT *VertexCount)
{
    const UINT Points = Ps4PatchControlPoints(Dev->Topology);

    if (Points == 0U || Points != Dev->Hs->AdvancedInfo.InputControlPoints)
        return E_INVALIDARG;
    if (!Dev->HasTessellation ||
        (Dev->Gs != NULL && (!Dev->HasTessellationGs || Dev->DrawAutoSource != NULL ||
                             (Dev->Gs->SoEntries == NULL && !Dev->Gs->IsSupportedStage))))
    {
        OutputDebugStringA("ps4d3d11: unsupported tessellation or GS behind it\n");
        return E_NOTIMPL;
    }
    /* The hardware counts the vertices of DrawAuto and leaves out an incomplete patch. */
    if (Dev->DrawAutoSource == NULL)
        *VertexCount -= *VertexCount % Points;
    return S_OK;
}

/* What the program of a stage depends on, besides its own code. */
static UINT64
Ps4TessLinkHash(PS4_GCN_STAGE Stage, const PS4_GCN_TESS_LAYOUT *Tess, const PS4_D3D11_SHADER *Gs)
{
    UINT64 Hashes[3];

    /* The LS depends only on what the HS reads. */
    if (Stage == PS4_GCN_STAGE_LS)
        return Ps4HashLinkLayout(&Tess->Ls, sizeof(Tess->Ls));
    Hashes[0] = Ps4HashLinkLayout(Tess, sizeof(*Tess));
    if (Gs == NULL)
        return Hashes[0];
    Hashes[1] = Stage == PS4_GCN_STAGE_ES ? Ps4HashLinkLayout(&Gs->PointGsLayout, sizeof(Gs->PointGsLayout)) :
                                            Ps4HashLinkLayout(Gs->SoEntries, Gs->SoEntryCount * sizeof(*Gs->SoEntries));
    Hashes[2] = Stage == PS4_GCN_STAGE_ES ? 0ULL : Ps4HashLinkLayout(Gs->SoStrideBytes, sizeof(Gs->SoStrideBytes));
    return Ps4HashLinkLayout(Hashes, sizeof(Hashes));
}

/* A domain shader is an ES (PS4_GCN_STAGE_ES) in front of the geometry shader Gs, or a
 * VS (PS4_GCN_STAGE_DS), which writes the stream output that a Gs without code declares. */
static HRESULT
Ps4ResolveTessStage(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Shader,
    PS4_GCN_STAGE Stage,
    const PS4_D3D11_ELEMENT_LAYOUT *Elements,
    const PS4_GCN_TESS_LAYOUT *Tess,
    const PS4_D3D11_SHADER *Gs,
    UINT64 Options,
    PS4_D3D11_SHADER_VARIANT **OutVar)
{
    const UINT64 LinkHash = Ps4TessLinkHash(Stage, Tess, Gs);
    PS4_D3D11_SHADER_VARIANT *Var;
    PS4_GCN_PROGRAM Prog;
    HRESULT Hr;
    int Result;

    if (Elements != NULL && (Elements->NumElements == 0U || !Shader->HasVertexInputs))
        Elements = NULL;
    Var = Ps4FindShaderVariant(Shader, Stage, LinkHash, Elements, Options, FALSE);
    if (Var == NULL)
    {
        ZeroMemory(&Prog, sizeof(Prog));
        if (Stage == PS4_GCN_STAGE_LS)
            Result = Ps4GcnCompileDxbcLs(Shader->CodeCopy, Shader->CodeDwords,
                                         Elements ? Elements->Elements : NULL,
                                         Elements ? Elements->NumElements : 0U, &Tess->Ls, &Prog);
        else if (Stage == PS4_GCN_STAGE_HS)
            Result = Ps4GcnCompileDxbcHs(Shader->CodeCopy, Shader->CodeDwords, Tess, &Prog);
        else if (Stage == PS4_GCN_STAGE_ES)
            Result = Ps4GcnCompileDxbcDsEs(Shader->CodeCopy, Shader->CodeDwords, 0U, Tess,
                                           &Gs->PointGsLayout, PS4_GCN_VS_SO_DESC_OFFSET, &Prog);
        else if (Gs != NULL)
            Result = Ps4GcnCompileDxbcDsSo(Shader->CodeCopy, Shader->CodeDwords, Shader->OutputSig,
                                           Shader->OutputSigCount, Options, 0U, Gs->SoEntries,
                                           Gs->SoEntryCount, Gs->SoStrideBytes, Tess, &Prog);
        else
            Result = Ps4GcnCompileDxbcDs(Shader->CodeCopy, Shader->CodeDwords, Shader->OutputSig,
                                         Shader->OutputSigCount, Options, 0U, Tess, &Prog);
        if (Result != 0)
        {
            Ps4DumpFailedDxbc(Shader, Options, &Prog);
            OutputDebugStringA(Prog.ErrorMsg);
            Ps4GcnFreeProgram(&Prog);
            return E_NOTIMPL;
        }
        Var = Ps4TakeVariantSlot(Shader);
        Hr = Ps4InstallShaderProgram(Dev, &Prog, Elements ? Elements->Elements : NULL,
                                     Elements ? Elements->NumElements : 0U,
                                     Elements ? Elements->LayoutHash : 0ULL, Options, FALSE, NULL, Var);
        Ps4GcnFreeProgram(&Prog);
        if (FAILED(Hr))
            return Hr;
        Var->LinkStage = Stage;
        Var->LinkLayoutHash = LinkHash;
    }
    *OutVar = Var;
    return S_OK;
}

/* Gs is NULL unless its code runs or its declaration is written. */
static HRESULT
Ps4ResolveTessPipeline(
    PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_ELEMENT_LAYOUT *Elements,
    const PS4_D3D11_SHADER *Gs,
    UINT64 DsOptions,
    PS4_TESS_PIPELINE *Out)
{
    const PS4_GCN_ADVANCED_STAGE_INFO *Hs = &Dev->Hs->AdvancedInfo;
    const BOOL Geometry = Gs != NULL && Gs->IsSupportedStage;
    HRESULT Hr;

    if (Dev->Vs->InterfaceCount != 0U || Dev->Hs->InterfaceCount != 0U || Dev->Ds->InterfaceCount != 0U)
        return E_NOTIMPL;
    if (Geometry && DsOptions != 0U)
        return E_NOTIMPL;
    ZeroMemory(Out, sizeof(*Out));
    if (Ps4GcnPlanTessLayout(Hs, &Dev->Ds->AdvancedInfo, &Out->Layout) != 0)
    {
        OutputDebugStringA("ps4d3d11: hull and domain shader do not link\n");
        return E_INVALIDARG;
    }
    Out->Config = Ps4WddmTessConfig(Hs->TessDomain, Hs->TessPartitioning, Hs->TessOutputPrimitive,
                                    Hs->InputControlPoints, Hs->OutputControlPoints);
    if (!Ps4Gfx7TessConfigValid(Hs->TessDomain, Hs->TessPartitioning, Hs->TessOutputPrimitive) ||
        Out->Layout.LdsBytesPerPatch > PS4_GFX7_TESS_MAX_LDS_BYTES ||
        Out->Layout.OffchipBytesPerPatch > PS4_GFX7_TESS_OFFCHIP_BLOCK_BYTES)
    {
        OutputDebugStringA("ps4d3d11: patch does not fit a thread group\n");
        return E_NOTIMPL;
    }
    Hr = Ps4ResolveTessStage(Dev, Dev->Vs, PS4_GCN_STAGE_LS, Elements, &Out->Layout, NULL, 0U, &Out->Ls);
    if (SUCCEEDED(Hr))
        Hr = Ps4ResolveTessStage(Dev, Dev->Hs, PS4_GCN_STAGE_HS, NULL, &Out->Layout, NULL, 0U, &Out->Hs);
    if (SUCCEEDED(Hr))
        Hr = Ps4ResolveTessStage(Dev, Dev->Ds, Geometry ? PS4_GCN_STAGE_ES : PS4_GCN_STAGE_DS, NULL,
                                 &Out->Layout, Gs, DsOptions, &Out->Ds);
    /* The tessellator counts patches for the geometry shader too. */
    if (Geometry)
        Out->Layout.UsesPrimitiveId |= Gs->PointGsLayout.UsesPrimitiveId;
    return Hr;
}

/* What the tessellator makes for the rasterizer or a geometry shader. */
static ULONG
Ps4TessTopology(const PS4_D3D11_SHADER *Hs)
{
    return Hs->AdvancedInfo.TessOutputPrimitive == 1U ? PS4_3D_TOPO_POINTLIST :
           Hs->AdvancedInfo.TessOutputPrimitive == 2U ? PS4_3D_TOPO_LINELIST : PS4_3D_TOPO_TRILIST;
}

/* Every draw waits for the ones before it, so one ring is enough. */
static HRESULT
Ps4EnsureTessRing(PS4_D3D11_DEVICE *Dev)
{
    C_ASSERT((PS4_D3D11_PAGE_SIZE & 0xFFU) == 0U);
    return Dev->hTessRing != 0 ? S_OK :
           Ps4AllocateStandaloneLinear(Dev, PS4_GFX7_TESS_RING_BYTES, &Dev->hTessRing, NULL);
}

/* HS, DS and ring. The LS takes the path of every vertex shader. */
static VOID
Ps4EmitTessStages(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, const PS4_TESS_PIPELINE *Tess)
{
    PS4_3D_TESS_DRAW *Draw = Ps4WddmTessMutable(Cmd);

    Draw->Hs.CodeSizeBytes = Tess->Hs->CodeSizeBytes;
    Draw->Hs.PgmRsrc1 = Tess->Hs->PgmRsrc1;
    Draw->Hs.PgmRsrc2 = Tess->Hs->PgmRsrc2;
    Draw->Ds.CodeSizeBytes = Tess->Ds->CodeSizeBytes;
    Draw->Ds.PgmRsrc1 = Tess->Ds->PgmRsrc1;
    Draw->Ds.PgmRsrc2 = Tess->Ds->PgmRsrc2;
    Draw->RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Draw->Config = Tess->Config;
    Draw->LdsBytesPerPatch = Tess->Layout.LdsBytesPerPatch;
    Draw->OffchipBytesPerPatch = Tess->Layout.OffchipBytesPerPatch;
    Draw->Flags = Tess->Layout.UsesPrimitiveId ? PS4_3D_TESS_USES_PRIMITIVE_ID : 0UL;
    Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_TESS_HS_PATCH_OFFSET(Cmd), Tess->Hs->hCodeAllocation, 0, FALSE);
    Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_TESS_DS_PATCH_OFFSET(Cmd), Tess->Ds->hCodeAllocation, 0, FALSE);
    Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_TESS_RING_PATCH_OFFSET(Cmd), Dev->hTessRing, 0, TRUE);
    Tess->Hs->LastQueuedBatch = Dev->CurrentBatch;
    Tess->Ds->LastQueuedBatch = Dev->CurrentBatch;
}

/* The scratch size of a wave in a record: one ring serves the waves of every stage. */
static UINT
Ps4ScratchWaveBytes(UINT WaveBytes, const PS4_D3D11_SHADER_VARIANT *Var)
{
    return Var != NULL && Var->ScratchBytesPerWave > WaveBytes ? Var->ScratchBytesPerWave : WaveBytes;
}

/* What a section adds to a record with ExtBytes of sections. */
static UINT
Ps4ExtSectionBytes(UINT Count, UINT ExtBytes)
{
    return Count == 0U ? 0U :
           (UINT)((ExtBytes == 0U ? sizeof(PS4_3D_EXT_HEADER) : 0U) +
                  sizeof(PS4_3D_EXT_SECTION) + Count * sizeof(PS4_3D_SRV_BINDING));
}

/* Appends a section of unbound slots. The caller has reserved Ps4ExtSectionBytes. */
static PS4_3D_SRV_BINDING *
Ps4AppendExtSection(PS4_WDDM_3D_CMD *Cmd, UINT Stage, UINT FirstSlot, UINT Count)
{
    PS4_3D_EXT_HEADER *Header = (PS4_3D_EXT_HEADER *)(Cmd + 1);
    PS4_3D_EXT_SECTION *Section;

    if (Cmd->Size == sizeof(*Cmd))
    {
        Header->Magic = PS4_3D_EXT_MAGIC;
        Header->SectionCount = 0;
        Cmd->Size += sizeof(*Header);
    }
    Section = (PS4_3D_EXT_SECTION *)((BYTE *)Cmd + Cmd->Size);
    Section->Stage = Stage;
    Section->FirstSlot = FirstSlot;
    Section->Count = Count;
    Section->Reserved = 0;
    ZeroMemory(Section + 1, Count * sizeof(PS4_3D_SRV_BINDING));
    ++Header->SectionCount;
    Cmd->Size += (ULONG)(sizeof(*Section) + Count * sizeof(PS4_3D_SRV_BINDING));
    return (PS4_3D_SRV_BINDING *)(Section + 1);
}

/* Every record waits for the ones before it, so one ring is enough. A ring with fewer
 * waves only lets fewer of them run at once. May flush, so call it before the record. */
static HRESULT
Ps4EnsureScratchRing(PS4_D3D11_DEVICE *Dev, UINT WaveBytes)
{
    UINT Minimum, Bytes;
    D3DKMT_HANDLE hRing = 0;
    HRESULT Hr;

    if (WaveBytes == 0U)
        return S_OK;
    if (!Dev->HasShaderScratch || WaveBytes > PS4_3D_SCRATCH_MAX_WAVE ||
        (WaveBytes & (PS4_3D_SCRATCH_WAVE_ALIGN - 1U)) != 0U)
        return E_NOTIMPL;
    Minimum = WaveBytes * PS4_3D_SCRATCH_MIN_WAVES;
    Bytes = WaveBytes > PS4_D3D11_SCRATCH_RING_BYTES / PS4_3D_SCRATCH_MAX_WAVES ?
                PS4_D3D11_SCRATCH_RING_BYTES : WaveBytes * PS4_3D_SCRATCH_MAX_WAVES;
    if (Bytes < Minimum)
        Bytes = Minimum;
    if (Dev->ScratchRingBytes >= Bytes)
        return S_OK;

    Hr = Ps4AllocateStandaloneLinear(Dev, Bytes, &hRing, &Bytes);
    if (FAILED(Hr))
    {
        if (Dev->ScratchRingBytes >= Minimum)
            return S_OK;
        Hr = Ps4AllocateStandaloneLinear(Dev, Minimum, &hRing, &Bytes);
        if (FAILED(Hr))
            return Hr;
    }
    if (Dev->hScratchRing != 0)
    {
        if (Dev->CommandOffset > 0 && Dev->ScratchRingBatch == Dev->CurrentBatch)
        {
            Hr = Ps4FlushCommandBuffer(Dev);
            if (FAILED(Hr))
            {
                Ps4DeallocateStandalone(Dev, hRing);
                return Hr;
            }
        }
        Ps4DeallocateStandalone(Dev, Dev->hScratchRing);
    }
    Dev->hScratchRing = hRing;
    Dev->ScratchRingBytes = Bytes;
    return S_OK;
}

/* Appends the scratch section, which is behind the SRV sections. The caller has reserved
 * Ps4ExtSectionBytes and one patch. */
static VOID
Ps4EmitScratchRing(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, UINT WaveBytes)
{
    PS4_3D_SRV_BINDING *Ring;

    if (WaveBytes == 0U)
        return;
    Ring = Ps4AppendExtSection(Cmd, PS4_3D_EXT_STAGE_SCRATCH, 0U, 1U);
    Ring->Flags = PS4_3D_SRV_FLAG_BUFFER;
    Ring->Width = WaveBytes;
    Ring->ByteSize = Dev->ScratchRingBytes;
    Ps4AddPatchAddr(Dev, CmdOff, (UINT)((BYTE *)&Ring->Address - (BYTE *)Cmd), Dev->hScratchRing, 0, TRUE);
    Dev->ScratchRingBatch = Dev->CurrentBatch;
}

static HRESULT
Ps4ResolvePsVariant(PS4_D3D11_DEVICE *Dev, UINT64 Options, const PS4_GCN_PS_LANES *PsLanes,
                    PS4_D3D11_SHADER_VARIANT **OutVar)
{
    PS4_D3D11_SHADER *Shader = Dev->Ps;
    const PS4_GCN_PS_LANES Identity = {0};
    HRESULT Hr;
    UINT i;

    for (i = 0; i < RTL_NUMBER_OF(Shader->Variants); ++i)
    {
        PS4_D3D11_SHADER_VARIANT *Var = &Shader->Variants[i];
        if (Var->Valid && Var->CompileOptions == Options &&
            memcmp(&Var->PsLanes, PsLanes ? PsLanes : &Identity, sizeof(Var->PsLanes)) == 0)
        {
            *OutVar = Var;
            return S_OK;
        }
    }

    *OutVar = &Shader->Variants[Shader->NextEvictSlot];
    Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0, Options, FALSE, PsLanes, *OutVar);
    if (SUCCEEDED(Hr))
        Shader->NextEvictSlot = (Shader->NextEvictSlot + 1U) % RTL_NUMBER_OF(Shader->Variants);
    return Hr;
}

/* Whether PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS suits the volumes that a program reads. */
static BOOL
Ps4VolumesHaveNativeMips(const PS4_D3D11_SHADER_VARIANT *Var, PS4_D3D11_SRV *const *Views)
{
    UINT i;

    for (i = 0; i < ARRAYSIZE(Var->SrvSlots); ++i)
    {
        const PS4_D3D11_SRV *Srv = Var->SrvSlots[i] != PS4_GCN_UNUSED_BINDING ? Views[Var->SrvSlots[i]] : NULL;

        if (Srv != NULL && !Srv->IsBuffer && Srv->Dimension == D3D10DDIRESOURCE_TEXTURE3D &&
            Srv->Resource != NULL && !Srv->Resource->NativeMips && Srv->MipLevels > 1U)
            return FALSE;
    }
    return TRUE;
}

/* Raw DDI SHDR carries no DXBC semantic names. Match user entries by ordinal,
 * excluding system values such as SV_Position. */
static PS4_GCN_COMPONENT_LINKAGE_RESULT
Ps4PlanDdiComponentLinkage(const PS4_D3D11_SHADER *Vs,
                           const PS4_D3D11_SHADER *Ps,
                           UINT PsRegister,
                           PS4_GCN_COMPONENT_LINKAGE *Out)
{
    PS4_GCN_COMPONENT_LINKAGE Plan =
        {0u, {0xffu, 0xffu, 0xffu, 0xffu},
             {0xffu, 0xffu, 0xffu, 0xffu}};
    UINT FirstRegister = PS4_GCN_MAX_SIG_ENTRIES;
    UINT PsOrdinal = 0, PsMatches = 0, i;
    BOOL Remap = FALSE;

    for (i = 0; i < Ps->InputSigCount; ++i)
    {
        const PS4_GCN_SIG_ENTRY *Input = &Ps->InputSig[i];
        const PS4_GCN_SIG_ENTRY *Output = NULL;
        UINT VsOrdinal = 0, j, Dst, Src = 0;

        if (Input->SystemValue != PS4_SV_UNDEFINED)
            continue;
        if (Input->Register == PsRegister)
        {
            for (j = 0; j < Vs->OutputSigCount; ++j)
            {
                if (Vs->OutputSig[j].SystemValue == PS4_SV_UNDEFINED &&
                    VsOrdinal++ == PsOrdinal)
                {
                    Output = &Vs->OutputSig[j];
                    break;
                }
            }
            if (Output == NULL || !Input->Mask || !Output->Mask ||
                (Plan.PsMask & Input->Mask))
                return PS4_GCN_COMPONENT_LINKAGE_DEFAULT;
            if (FirstRegister == PS4_GCN_MAX_SIG_ENTRIES)
                FirstRegister = Output->Register;
            Remap |= Output->Register != FirstRegister;
            for (Dst = 0; Dst < 4; ++Dst)
            {
                if (!(Input->Mask & (1U << Dst)))
                    continue;
                while (Src < 4 && !(Output->Mask & (1U << Src)))
                    ++Src;
                if (Src == 4)
                    return PS4_GCN_COMPONENT_LINKAGE_DEFAULT;
                Plan.SourceRegister[Dst] = (UCHAR)Output->Register;
                Plan.SourceLane[Dst] = (UCHAR)Src;
                Remap |= Dst != Src;
                ++Src;
            }
            Plan.PsMask |= (UCHAR)Input->Mask;
            ++PsMatches;
        }
        ++PsOrdinal;
    }
    if (PsMatches == 0)
        return PS4_GCN_COMPONENT_LINKAGE_LEGACY;
    *Out = Plan;
    return Remap ? PS4_GCN_COMPONENT_LINKAGE_REMAP :
                   PS4_GCN_COMPONENT_LINKAGE_DIRECT;
}

static HRESULT
Ps4LinkDrawInterpolators(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *Vs,
                        PS4_D3D11_SHADER_VARIANT **Ps, ULONG *Controls, UINT *Count)
{
    const PS4_D3D11_SHADER_VARIANT *Var = *Ps;
    const PS4_D3D11_SHADER *InputShader = Dev->Ds ? Dev->Ds : Dev->Vs;
    PS4_GCN_PS_LANES Lanes = {0};
    BOOL Remap = FALSE;
    UINT i;

    if (Dev->Gs != NULL && Dev->Gs->IsSupportedStage &&
        (Dev->Gs->SoEntries == NULL ||
         (Dev->Gs->IsSoGeometry && Dev->Gs->SoRasterizedStream != UINT_MAX)))
    {
        InputShader = Dev->Gs;
        Vs = &Dev->Gs->GsCopyVsVariant;
    }

    *Count = Var->ParamCount;
    for (i = 0; i < Var->ParamCount; ++i)
    {
        UCHAR WantedReg = Var->ParamRegMap[i];
        PS4_GCN_COMPONENT_LINKAGE Plan;
        PS4_GCN_COMPONENT_LINKAGE_RESULT Result = PS4_GCN_COMPONENT_LINKAGE_LEGACY;
        UINT Exports[4], Lane, j;
        ULONG ControlFlags = Var->PsInputCntl[i] &
                             ~(PS4_3D_PS_CNTL_OFFSET_MASK | PS4_D3D11_PS_CNTL_USE_DEFAULT);
        BOOL Linked;

        if (WantedReg == 0xFFU)
        {
            Controls[i] = Var->PsInputCntl[i];
            continue;
        }
        if (WantedReg != PS4_GCN_PARAM_PRIMITIVE_ID)
            Result = Ps4GcnPlanComponentLinkage(&InputShader->LinkageSignature,
                                               &Dev->Ps->LinkageSignature, WantedReg, &Plan);
        if (WantedReg != PS4_GCN_PARAM_PRIMITIVE_ID &&
            (!InputShader->LinkageSignature.Valid ||
             !Dev->Ps->LinkageSignature.Valid) &&
            Result == PS4_GCN_COMPONENT_LINKAGE_LEGACY)
            Result = Ps4PlanDdiComponentLinkage(
                InputShader, Dev->Ps, WantedReg, &Plan);
        Linked = Result == PS4_GCN_COMPONENT_LINKAGE_DIRECT || Result == PS4_GCN_COMPONENT_LINKAGE_REMAP;
        for (Lane = 0; Lane < 4U; ++Lane)
        {
            UCHAR Reg = Linked ? Plan.SourceRegister[Lane] : WantedReg;
            if (Linked && !(Plan.PsMask & (1U << Lane)))
            {
                Exports[Lane] = UINT_MAX;
                continue;
            }
            for (j = 0; j < Vs->ParamCount; ++j)
                if (Vs->ParamRegMap[j] == Reg)
                    break;
            if (j == Vs->ParamCount)
                break;
            Exports[Lane] = j;
        }
        if (Result == PS4_GCN_COMPONENT_LINKAGE_DEFAULT || Lane != 4U)
        {
            Controls[i] = PS4_D3D11_PS_CNTL_USE_DEFAULT | PS4_3D_PS_CNTL_DEFAULT_VAL(1) |
                          (Var->PsInputCntl[i] & PS4_3D_PS_CNTL_FLAT_SHADE);
            continue;
        }
        if (Result != PS4_GCN_COMPONENT_LINKAGE_REMAP)
        {
            for (Lane = 0; Exports[Lane] == UINT_MAX; ++Lane)
                ;
            Controls[i] = Exports[Lane] | ControlFlags;
            continue;
        }

        /* Split packed inputs only when their lanes come from different VS exports. */
        for (Lane = 0; Lane < 4U; ++Lane)
        {
            UINT Slot;
            if (Exports[Lane] == UINT_MAX)
                continue;
            for (j = 0; j < Lane; ++j)
                if (Exports[j] == Exports[Lane])
                    break;
            if (j < Lane)
                Lanes.Input[i][Lane] = Lanes.Input[i][j];
            else
            {
                for (j = 0; j < Lane; ++j)
                    if (Exports[j] != UINT_MAX)
                        break;
                Slot = i;
                if (j < Lane)
                {
                    const ULONG WantedControl = Exports[Lane] | ControlFlags;
                    for (Slot = 0; Slot < i; ++Slot)
                        if (Controls[Slot] == WantedControl)
                            break;
                    if (Slot == i)
                    {
                        for (Slot = Var->ParamCount; Slot < *Count; ++Slot)
                            if (Controls[Slot] == WantedControl)
                                break;
                        if (Slot == *Count)
                        {
                            if (*Count >= PS4_GCN_MAX_INTERP_PARAMS)
                            {
                                OutputDebugStringA("ps4d3d11: linked PS exceeds the SPI interpolator limit\n");
                                return E_NOTIMPL;
                            }
                            ++*Count;
                        }
                    }
                    Lanes.Input[i][Lane] = (UCHAR)(Slot + 1U);
                }
                Controls[Slot] = Exports[Lane] | ControlFlags;
            }
        }
        Lanes.Xor[i] = Ps4GcnPackComponentLinkage(&Plan);
        Remap = TRUE;
    }

    return Remap ? Ps4ResolvePsVariant(Dev, Var->CompileOptions, &Lanes, Ps) : S_OK;
}

/* The same for every draw with the same programs, so match their signatures once. */
static HRESULT
Ps4LinkCachedInterpolators(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *ExportVar,
                           PS4_D3D11_SHADER_VARIANT **Ps, ULONG *Controls, UINT *Count)
{
    const PS4_D3D11_SHADER_VARIANT *PsIn = *Ps;
    const UINT Hash = ((UINT)((ULONG_PTR)PsIn >> 4) * 31U + (UINT)((ULONG_PTR)ExportVar >> 4)) * 2654435769U;
    PS4_D3D11_LINK *Link = &Dev->Links[Hash >> 26];
    HRESULT Hr;

    if (Link->PsIn == PsIn && Link->ExportVar == ExportVar && Link->Epoch == Dev->LinkEpoch &&
        Link->Vs == Dev->Vs && Link->Ds == Dev->Ds && Link->Gs == Dev->Gs)
    {
        *Ps = Link->PsOut;
        *Count = Link->Count;
        memcpy(Controls, Link->Controls, Link->Count * sizeof(Controls[0]));
        return S_OK;
    }

    Hr = Ps4LinkDrawInterpolators(Dev, ExportVar, Ps, Controls, Count);
    if (FAILED(Hr))
        return Hr;
    Link->Epoch = Dev->LinkEpoch;
    Link->Vs = Dev->Vs;
    Link->Ds = Dev->Ds;
    Link->Gs = Dev->Gs;
    Link->ExportVar = ExportVar;
    Link->PsIn = PsIn;
    Link->PsOut = *Ps;
    Link->Count = *Count;
    memcpy(Link->Controls, Controls, *Count * sizeof(Controls[0]));
    return Hr;
}

static VOID
Ps4CopySignatures(
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSigs,
    PS4_D3D11_SHADER *Shader)
{
    UINT i;

    Shader->InputSigCount = 0;
    Shader->OutputSigCount = 0;
    Shader->HasVertexInputs = FALSE;

    if (pSigs == NULL)
    {
        if (Shader->Stage == PS4_GCN_STAGE_VS)
            Shader->HasVertexInputs = TRUE;
        return;
    }

    if (pSigs->pInputSignature != NULL && pSigs->NumInputSignatureEntries > 0)
    {
        UINT Count = pSigs->NumInputSignatureEntries;
        if (Count > PS4_GCN_MAX_SIG_ENTRIES)
            Count = PS4_GCN_MAX_SIG_ENTRIES;
        for (i = 0; i < Count; ++i)
        {
            Shader->InputSig[i].SystemValue = pSigs->pInputSignature[i].SystemValue;
            Shader->InputSig[i].Register = pSigs->pInputSignature[i].Register;
            Shader->InputSig[i].Mask = pSigs->pInputSignature[i].Mask;
            Shader->InputSig[i].SemanticIndex = i;
            Shader->InputSig[i].InterpolationMode = 0;
            if (pSigs->pInputSignature[i].SystemValue == PS4_SV_UNDEFINED)
                Shader->HasVertexInputs = TRUE;
        }
        Shader->InputSigCount = Count;
    }

    if (pSigs->pOutputSignature != NULL && pSigs->NumOutputSignatureEntries > 0)
    {
        UINT Count = pSigs->NumOutputSignatureEntries;
        if (Count > PS4_GCN_MAX_SIG_ENTRIES)
            Count = PS4_GCN_MAX_SIG_ENTRIES;
        for (i = 0; i < Count; ++i)
        {
            Shader->OutputSig[i].SystemValue = pSigs->pOutputSignature[i].SystemValue;
            Shader->OutputSig[i].Register = pSigs->pOutputSignature[i].Register;
            Shader->OutputSig[i].Mask = pSigs->pOutputSignature[i].Mask;
            Shader->OutputSig[i].SemanticIndex = i;
            Shader->OutputSig[i].InterpolationMode = 0;
        }
        Shader->OutputSigCount = Count;
    }
}

static VOID
Ps4CopySignatures11_1(
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures,
    PS4_D3D11_SHADER *Shader)
{
    UINT i;

    Shader->InputSigCount = 0;
    Shader->OutputSigCount = 0;
    Shader->HasVertexInputs = FALSE;

    if (Signatures == NULL)
    {
        if (Shader->Stage == PS4_GCN_STAGE_VS)
            Shader->HasVertexInputs = TRUE;
        return;
    }

    if (Signatures->pInputSignature != NULL &&
        Signatures->NumInputSignatureEntries != 0)
    {
        UINT Count = Signatures->NumInputSignatureEntries;
        if (Count > PS4_GCN_MAX_SIG_ENTRIES)
            Count = PS4_GCN_MAX_SIG_ENTRIES;
        for (i = 0; i < Count; ++i)
        {
            Shader->InputSig[i].SystemValue =
                Signatures->pInputSignature[i].SystemValue;
            Shader->InputSig[i].Register =
                Signatures->pInputSignature[i].Register;
            Shader->InputSig[i].Mask =
                Signatures->pInputSignature[i].Mask;
            Shader->InputSig[i].SemanticIndex = i;
            Shader->InputSig[i].InterpolationMode = 0;
            if ((UINT)Signatures->pInputSignature[i].SystemValue ==
                (UINT)PS4_SV_UNDEFINED)
            {
                Shader->HasVertexInputs = TRUE;
            }
        }
        Shader->InputSigCount = Count;
    }

    if (Signatures->pOutputSignature != NULL &&
        Signatures->NumOutputSignatureEntries != 0)
    {
        UINT Count = Signatures->NumOutputSignatureEntries;
        if (Count > PS4_GCN_MAX_SIG_ENTRIES)
            Count = PS4_GCN_MAX_SIG_ENTRIES;
        for (i = 0; i < Count; ++i)
        {
            Shader->OutputSig[i].SystemValue =
                Signatures->pOutputSignature[i].SystemValue;
            Shader->OutputSig[i].Register =
                Signatures->pOutputSignature[i].Register;
            Shader->OutputSig[i].Mask =
                Signatures->pOutputSignature[i].Mask;
            Shader->OutputSig[i].SemanticIndex = i;
            Shader->OutputSig[i].InterpolationMode = 0;
        }
        Shader->OutputSigCount = Count;
    }
}

/* ============================================================================
 * Resource Management (Create, Open, Destroy, Map, Unmap, Update, Copy, Blt)
 * ============================================================================ */

static BOOL
Ps4ResourceDimensionsSupported(const PS4_D3D11_RESOURCE_LIMITS *Limits, const D3D11DDIARG_CREATERESOURCE *Create)
{
    UINT Mips = Create != NULL && Create->MipLevels ? Create->MipLevels : 1U;
    UINT Array = Create != NULL && Create->ArraySize ? Create->ArraySize : 1U;
    UINT Width, Height, Depth;

    if (Create == NULL || !Mips || !Array || Array > Limits->TextureArray * 6U ||
        Mips > 15U)
        return FALSE;
    if (Create->ResourceDimension == D3D10DDIRESOURCE_BUFFER ||
        Create->ResourceDimension == D3D11DDIRESOURCE_BUFFEREX)
    {
        Width = Create->pMipInfoList != NULL ?
            (Create->pMipInfoList[0].TexelWidth ?
             Create->pMipInfoList[0].TexelWidth : Create->pMipInfoList[0].PhysicalWidth) : 16U;
        return Width != 0 && Width <= Limits->BufferBytes &&
               Mips == 1U && Array == 1U;
    }
    if (Create->pMipInfoList == NULL)
        return FALSE;
    Width = Create->pMipInfoList[0].TexelWidth;
    Height = Create->pMipInfoList[0].TexelHeight;
    Depth = Create->pMipInfoList[0].TexelDepth;
    if (Width == 0 || (Create->ResourceDimension != D3D10DDIRESOURCE_TEXTURE1D &&
                       Height == 0) ||
        (Create->ResourceDimension == D3D10DDIRESOURCE_TEXTURE3D && Depth == 0) ||
        Width > Limits->TextureDimension ||
        Height > Limits->TextureDimension)
        return FALSE;
    switch (Create->ResourceDimension)
    {
        case D3D10DDIRESOURCE_TEXTURE1D:
            return Array <= Limits->TextureArray;
        case D3D10DDIRESOURCE_TEXTURE2D:
            return Array <= Limits->TextureArray;
        case D3D10DDIRESOURCE_TEXTURECUBE:
            return Width == Height && Array % 6U == 0 &&
                   Array / 6U <= Limits->TextureArray;
        case D3D10DDIRESOURCE_TEXTURE3D:
            return Array == 1U && Depth <= PS4_D3D11_MAX_TEXTURE3D_DIMENSION;
        default:
            return FALSE;
    }
}

static SIZE_T APIENTRY
Ps4CalcPrivateResourceSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATERESOURCE *pCreateResource)
{
    (VOID)hDevice;
    (VOID)pCreateResource;
    return sizeof(PS4_D3D11_RESOURCE);
}

static SIZE_T APIENTRY
Ps4CalcPrivateOpenedResourceSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_OPENRESOURCE *pOpenResource)
{
    (VOID)hDevice;
    (VOID)pOpenResource;
    return sizeof(PS4_D3D11_RESOURCE);
}

static BOOL
Ps4NativeMipLayout(
    const PS4_D3D11_RESOURCE *Res,
    UINT Width,
    UINT Height,
    UINT Depth,
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS],
    ULONG *Span)
{
    PS4_GFX7_MIP_DESC Desc = {0};

    Desc.Width = Width;
    Desc.Height = Res->Dimension == D3D10DDIRESOURCE_TEXTURE1D ? 1U : Height;
    Desc.Depth = Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D ? Depth : 1U;
    Desc.Layers = Res->ArraySize;
    Desc.Levels = Res->MipLevels;
    Desc.ElementBytes = Res->BytesPerPixel;
    Desc.BlockCompressed = Res->IsBlockCompressed != FALSE;
    return Ps4Gfx7MipLayout(&Desc, Levels, Span);
}

/* Marks a resource with the span of the native mip layout by the views that it has. */
static VOID
Ps4SetNativeMips(PS4_D3D11_RESOURCE *Res, UINT Width, UINT Height, ULONG Span)
{
    PS4_GFX7_MIP2D_LEVEL Levels[PS4_GFX7_MIP2D_MAX_LEVELS];
    ULONG Mip2dSpan;

    /* Both layouts are the same here, but only these views support a resource min LOD. */
    Res->NativeMip2d = Res->Dimension == D3D10DDIRESOURCE_TEXTURE2D && Res->ArraySize == 1U &&
                       Ps4WddmIsNativeMip2dColorFormat(Res->Ps4Format) &&
                       Ps4Gfx7Mip2dLayout(Width, Height, Res->MipLevels, Levels, &Mip2dSpan) && Mip2dSpan == Span;
    Res->NativeMips = !Res->NativeMip2d;
    Res->BcTiled = Res->IsBlockCompressed;
}

/*
 * TRUE if the resource gets the mip layout of the texture unit. The unit derives the place
 * of every level but the first of a view, so only this layout can be sampled with mips.
 */
static BOOL
Ps4UseNativeMips(
    const PS4_D3D11_RESOURCE *Res,
    const D3D11DDIARG_CREATERESOURCE *Args,
    BOOL IsDepth,
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS],
    ULONG *Span)
{
    /* 4 is D3D11_RESOURCE_MISC_TEXTURECUBE, which the DDI does not name. */
    const UINT Misc = Res->MiscFlags & ~(D3D10_DDI_RESOURCE_AUTO_GEN_MIP_MAP | 4U |
                                         D3D11_DDI_RESOURCE_MISC_RESOURCE_CLAMP |
                                         /* The last two ask for a keyed mutex and for an NT handle. */
                                         D3D10_DDI_RESOURCE_MISC_SHARED | 0x100U | 0x800U);
    const UINT Bind = Res->BindFlags & ~(D3D10_DDI_BIND_SHADER_RESOURCE | D3D10_DDI_BIND_RENDER_TARGET |
                                         D3D11_DDI_BIND_UNORDERED_ACCESS);
    /* Other BC images with one level have the tiling of PS4_3D_SRV_FLAG_BC_1D. */
    const BOOL DynamicBc = Res->IsBlockCompressed && Res->Usage == D3D10_DDI_USAGE_DYNAMIC && !Res->IsShared;
    const BOOL SingleBc = Res->IsBlockCompressed && (Misc != Res->MiscFlags ||
                                                     Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D);

    if ((Res->MipLevels <= 1U && !SingleBc) || IsDepth || Res->MsaaSamples || Res->IsPrimary ||
        Misc != 0U || Bind != 0U || !(Res->BindFlags & D3D10_DDI_BIND_SHADER_RESOURCE) ||
        (Res->Usage != D3D10_DDI_USAGE_IMMUTABLE && Res->Usage != D3D10_DDI_USAGE_DEFAULT && !DynamicBc) ||
        Res->DxgiFormat == DXGI_FORMAT_NV12 || Args->pMipInfoList == NULL || Args->SampleDesc.Count != 1U)
        return FALSE;
    /* The CPU maps a tiled image through its linear copy, which only dynamic textures have. */
    if (Res->IsBlockCompressed && (Res->BindFlags != D3D10_DDI_BIND_SHADER_RESOURCE ||
                                   (Res->MapFlags != 0U && !DynamicBc)))
        return FALSE;

    return Ps4NativeMipLayout(Res, Args->pMipInfoList[0].TexelWidth, Args->pMipInfoList[0].TexelHeight,
                              Args->pMipInfoList[0].TexelDepth, Levels, Span);
}

/*
 * Places the slices of a depth texture that has several, with the pitches and offsets already
 * set for stencil planes between the slices. The depth of all slices of a level must be
 * contiguous for views of them, and so must the stencil. Views of several levels need the
 * native mip layout of both planes, whose sampling has a gate. FALSE if the size overflows.
 */
static BOOL
Ps4PlaceDepthPlanes(const PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, UINT *Size)
{
    const BOOL HasStencil = Ps4HasSeparateStencilPlane(Res->DxgiFormat, Res->Ps4Format);
    const PS4_D3D11_SUBRESOURCE *Base = &Res->Subresources[0];
    PS4_GFX7_MIP_LEVEL Depth[PS4_GFX7_MIP_MAX_LEVELS], Stencil[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_GFX7_MIP_DESC Desc = {0};
    ULONG DepthSpan, StencilSpan = 0;
    UINT64 End = 0;
    UINT m, a;

    if (!Res->DepthTiled || Res->IsShared || Res->SubresourceCount <= 1U)
        return TRUE;
    Desc.Width = Base->Width;
    Desc.Height = Base->Height;
    Desc.Depth = 1U;
    Desc.Layers = Res->ArraySize;
    Desc.Levels = Res->MipLevels;
    Desc.DepthTiled = TRUE;
    if (Dev->HasDepthMips && Dev->HasDepthPlanes && Res->MipLevels > 1U &&
        (Res->BindFlags & D3D10_DDI_BIND_SHADER_RESOURCE) != 0U)
    {
        Desc.ElementBytes = 1U;
        Res->NativeDepth = !HasStencil || Ps4Gfx7MipLayout(&Desc, Stencil, &StencilSpan);
        Desc.ElementBytes = Res->BytesPerPixel;
        Res->NativeDepth = Res->NativeDepth && Ps4Gfx7MipLayout(&Desc, Depth, &DepthSpan);
    }
    if (Res->NativeDepth)
        End = (UINT64)DepthSpan + StencilSpan;
    else if (!HasStencil || !Dev->HasDepthPlanes)
        return TRUE;
    else
        for (m = 0; m < Res->MipLevels; ++m)
        {
            const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[m];

            Depth[m].Offset = (ULONG)End;
            Depth[m].PitchBytes = Sub->RowPitch;
            Depth[m].SliceBytes = Sub->RowPitch * Ps4AlignUpU32(Sub->Height, 8U);
            End += (UINT64)Depth[m].SliceBytes * Res->ArraySize;
        }
    if (End > UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U))
        return FALSE;
    if (!Res->NativeDepth)
    {
        DepthSpan = (ULONG)End;
        for (m = 0; m < Res->MipLevels; ++m)
        {
            Stencil[m].Offset = (ULONG)End - DepthSpan;
            Stencil[m].SliceBytes = Depth[m].SliceBytes / Res->BytesPerPixel;
            End += (UINT64)Stencil[m].SliceBytes * Res->ArraySize;
        }
        if (End > UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U))
            return FALSE;
    }

    for (m = 0; m < Res->MipLevels; ++m)
        for (a = 0; a < Res->ArraySize; ++a)
        {
            PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[m + a * Res->MipLevels];

            Sub->Offset = Depth[m].Offset + a * Depth[m].SliceBytes;
            Sub->RowPitch = Depth[m].PitchBytes;
            Sub->SlicePitch = Depth[m].SliceBytes;
            if (HasStencil)
                Sub->StencilOffset = DepthSpan + Stencil[m].Offset + a * Stencil[m].SliceBytes;
        }
    *Size = (UINT)End;
    return TRUE;
}

/* Use the linear VRAM preference only for private GPU textures, not for resources used
 * for display, sharing, GDI, or CPU mapping. Depth textures need the opt-in switch. */
static BOOL
Ps4TexturePrefersVram(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_RESOURCE *Res,
    BOOL IsDepth)
{
    if (Res->IsPrimary || Res->IsShared || Res->MiscFlags != 0 || Res->MapFlags != 0 ||
        Res->Dimension != D3D10DDIRESOURCE_TEXTURE2D || Res->MsaaSamples ||
        Res->Ps4Format == PS4_3D_FMT_UNKNOWN)
        return FALSE;
    if (IsDepth)
        return Dev->DepthInVram && Res->Usage == D3D10_DDI_USAGE_DEFAULT &&
               (Res->BindFlags & ~D3D10_DDI_BIND_SHADER_RESOURCE) == D3D10_DDI_BIND_DEPTH_STENCIL;
    return (Res->Usage == D3D10_DDI_USAGE_DEFAULT || Res->Usage == D3D10_DDI_USAGE_IMMUTABLE) &&
           Res->BindFlags != 0 &&
           !(Res->BindFlags & ~(D3D10_DDI_BIND_RENDER_TARGET | D3D10_DDI_BIND_SHADER_RESOURCE));
}

/* Whether a discard may give the resource another allocation, so that it does not wait for the
 * GPU. The program must not depend on the content of what it does not write, so a texture needs
 * to be a single subresource. Programs also replace whole constant buffers with UpdateSubresource. */
static BOOL
Ps4WantsRenameRing(const PS4_D3D11_RESOURCE *Res)
{
    if (Res->IsShared || Res->IsPrimary)
        return FALSE;
    if (Res->Dimension == D3D10DDIRESOURCE_BUFFER && Res->Usage == D3D10_DDI_USAGE_DEFAULT)
        return Res->MapFlags == 0 && Res->BindFlags == D3D10_DDI_BIND_CONSTANT_BUFFER;
    if (Res->Usage != D3D10_DDI_USAGE_DYNAMIC)
        return FALSE;
    if (Res->Dimension == D3D10DDIRESOURCE_BUFFER || Res->Dimension == D3D11DDIRESOURCE_BUFFEREX)
        return TRUE;
    if (Res->SubresourceCount != 1U)
        return FALSE;
    return Res->BcShadow != NULL ||
           (Res->MiscFlags == 0 && !Res->HasSoftGpuPrivate && Res->MsaaSamples == 0 && !Res->DepthTiled &&
            !Res->BcTiled && !Res->BcExpanded && Res->DxgiFormat != DXGI_FORMAT_NV12 &&
            Res->TotalAllocBytes <= PS4_D3D11_DYNAMIC_TEXTURE_BYTES);
}

static VOID APIENTRY
Ps4CreateResource(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATERESOURCE *pCreateResource,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;
    D3DDDICB_ALLOCATE Alloc;
    D3DDDI_ALLOCATIONINFO AllocInfo;
    SOFTGPU_ALLOCATION_PRIVATE_DATA SoftGpuPriv;
    PS4_D3D11_SHARED_RESOURCE_DESC SharedDesc;
    UINT LinearSize = 0;
    SOFTGPU_LINEAR_ALLOCATION_DATA LinearPrivate;
    BOOL IsBgrx = FALSE;
    BOOL IsDepth = FALSE;
    BOOL UseSoftGpuPrivate = FALSE;
    BOOL PreferLocal;
    UINT MipLevels;
    UINT ArraySize;
    UINT SubCount;
    UINT Offset = 0;
    UINT a, m;
    HRESULT Hr;
    UINT MsaaPitch = 0, MsaaBytes = 0;

    if (Dev == NULL || Res == NULL || pCreateResource == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Ps4ResourceDimensionsSupported(&Dev->Limits, pCreateResource))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    ZeroMemory(Res, sizeof(*Res));
    Res->hRTResource = hRTResource;
    Res->Dimension = pCreateResource->ResourceDimension;
    Res->Usage = pCreateResource->Usage;
    Res->BindFlags = pCreateResource->BindFlags;
    Res->MapFlags = pCreateResource->MapFlags;
    Res->MiscFlags = pCreateResource->MiscFlags;
    Res->DxgiFormat = pCreateResource->Format;
    Res->Ps4Format = Ps4DxgiToTextureFormat(Dev, pCreateResource->Format);
    Res->BytesPerPixel = Ps4DxgiFormatBpp(pCreateResource->Format);
    Res->StructureByteStride = pCreateResource->ByteStride;
    Res->IsBlockCompressed = Ps4DxgiIsBlockCompressed(pCreateResource->Format);
    Res->IsPrimary = (pCreateResource->pPrimaryDesc != NULL);
    Res->IsShared = ((pCreateResource->MiscFlags & D3D10_DDI_RESOURCE_MISC_SHARED) != 0);
    if (Res->DxgiFormat == DXGI_FORMAT_NV12)
    {
        const D3D10DDI_MIPINFO *Mip = pCreateResource->pMipInfoList;
        if (!Dev->HasUvdDecode || Res->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
            !Mip || !Mip->TexelWidth || !Mip->TexelHeight ||
            ((Mip->TexelWidth | Mip->TexelHeight) & 1) ||
            Mip->TexelWidth > PS4_UVD_H264_HD_WIDTH || Mip->TexelHeight > PS4_UVD_H264_HD_CODED_HEIGHT ||
            pCreateResource->MipLevels != 1 || pCreateResource->SampleDesc.Count != 1 ||
            Res->IsPrimary || Res->MiscFlags || pCreateResource->pInitialDataUP ||
            !((Res->Usage == D3D10_DDI_USAGE_DEFAULT && !Res->MapFlags &&
               (Res->BindFlags == 0 || Res->BindFlags == D3D11_BIND_DECODER)) ||
              (Res->Usage == D3D10_DDI_USAGE_STAGING && !Res->BindFlags)))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Res->BytesPerPixel = 1;
    }
    IsDepth = ((Res->BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) != 0) ||
              Ps4IsDepthFormat(Res->DxgiFormat);
    /* The application maps the texels of a staging texture. */
    if (Res->Usage == D3D10_DDI_USAGE_STAGING)
        IsDepth = FALSE;
    Res->DepthTiled = IsDepth && pCreateResource->SampleDesc.Count <= 1U;

    if (pCreateResource->SampleDesc.Count > 1U)
    {
        const D3D10DDI_MIPINFO *Mip = pCreateResource->pMipInfoList;
        UINT Samples = pCreateResource->SampleDesc.Count;
        /* A shader can load from no more slices, and D3D11 allows no larger arrays. */
        const UINT MaxSlices = 2048U;

        if (Res->Dimension != D3D10DDIRESOURCE_TEXTURE2D || Res->Usage != D3D10_DDI_USAGE_DEFAULT || Res->MapFlags != 0 ||
            Res->MiscFlags != 0 || Res->IsPrimary || pCreateResource->MipLevels != 1U ||
            pCreateResource->ArraySize == 0U || pCreateResource->ArraySize > MaxSlices ||
            (pCreateResource->SampleDesc.Quality != 0U && pCreateResource->SampleDesc.Quality != UINT_MAX &&
             !(Dev->HasExperimentalMsaaCenter &&
               !Ps4WddmIsMsaaStandardPatternFormat(Res->Ps4Format) &&
               (IsDepth || !Ps4MsaaTypelessColorSupported(Dev, Res->DxgiFormat)) &&
               pCreateResource->SampleDesc.Quality == PS4_D3D11_CENTER_MULTISAMPLE_PATTERN)) ||
            pCreateResource->pInitialDataUP != NULL || Mip == NULL)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        /* D3D11_STANDARD_MULTISAMPLE_PATTERN and quality zero use the same positions. */
        if (IsDepth)
        {
            PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
            ULONG DepthSrvFormat = Ps4ExperimentalMsaaDepthResourceFormat(Dev, Res->DxgiFormat);
            BOOL DepthSrv = DepthSrvFormat != PS4_3D_FMT_UNKNOWN &&
                (Res->BindFlags & ~D3D10_DDI_BIND_SHADER_RESOURCE) == D3D10_DDI_BIND_DEPTH_STENCIL &&
                (pCreateResource->ArraySize == 1U || Dev->HasMsaaTargets) &&
                pCreateResource->SampleDesc.Quality != PS4_D3D11_CENTER_MULTISAMPLE_PATTERN;
            UINT Bpp = Res->DxgiFormat == DXGI_FORMAT_D16_UNORM ||
                       DepthSrvFormat == PS4_3D_FMT_D16_UNORM ? 2U : 4U;
            if ((!DepthSrv && (Res->BindFlags != D3D10_DDI_BIND_DEPTH_STENCIL ||
                 !Ps4ExperimentalMsaaDepthFormat(Dev, Res->DxgiFormat))) ||
                !Ps4Gfx7LiverpoolDsvMsaaLayout(Mip->TexelWidth, Mip->TexelHeight, Samples, Bpp,
                                              Ps4WddmDsvHasStencil(Res->Ps4Format) != 0, &Layout))
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
            MsaaPitch = Layout.Z.Pitch * Bpp;
            MsaaBytes = Layout.AllocationBytes;
            if (DepthSrv)
                Res->Ps4Format = DepthSrvFormat;
        }
        else
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
            UINT Bpp = Ps4WddmMsaaColorBpp(Res->Ps4Format);
            const UINT Bindable = D3D10_DDI_BIND_RENDER_TARGET | D3D10_DDI_BIND_SHADER_RESOURCE;
            if ((!Ps4MsaaColorFormatSupported(Dev, Res->DxgiFormat) &&
                 !Ps4MsaaTypelessColorSupported(Dev, Res->DxgiFormat)) ||
                !Res->BindFlags || (Res->BindFlags & ~Bindable) ||
                (pCreateResource->ArraySize > 1U && !Dev->HasMsaaTargets &&
                 ((Res->DxgiFormat != DXGI_FORMAT_R8G8B8A8_UNORM && Res->DxgiFormat != DXGI_FORMAT_B8G8R8A8_UNORM) ||
                  (Res->BindFlags != D3D10_DDI_BIND_RENDER_TARGET &&
                   !Dev->HasExperimentalMsaaArray))) ||
                !Ps4Gfx7LiverpoolColorMsaaLayout(Mip->TexelWidth, Mip->TexelHeight, Samples, Bpp, &Layout))
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
            MsaaPitch = Layout.Color.Pitch * Bpp;
            MsaaBytes = Layout.AllocationBytes;
        }
        if (MsaaBytes > UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U) ||
            (pCreateResource->ArraySize > 1U &&
             !Ps4MsaaSlicePitch(MsaaBytes, pCreateResource->ArraySize, &MsaaBytes)))
        {
            Ps4SetError(Dev, E_OUTOFMEMORY);
            return;
        }
        Res->MsaaSamples = Samples;
        Res->MsaaCenter = pCreateResource->SampleDesc.Quality == PS4_D3D11_CENTER_MULTISAMPLE_PATTERN;
    }

    if (Res->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT)
    {
        UINT AllowedBindFlags = D3D10_DDI_BIND_DEPTH_STENCIL;
        if (Res->DxgiFormat == DXGI_FORMAT_R32G8X24_TYPELESS)
            AllowedBindFlags |= D3D10_DDI_BIND_SHADER_RESOURCE;
        if ((Res->Dimension != D3D10DDIRESOURCE_TEXTURE1D && Res->Dimension != D3D10DDIRESOURCE_TEXTURE2D &&
             Res->Dimension != D3D10DDIRESOURCE_TEXTURECUBE) ||
            (IsDepth ? Res->MapFlags != 0 || (Res->Usage != D3D10_DDI_USAGE_DEFAULT &&
                                             Res->Usage != D3D10_DDI_USAGE_IMMUTABLE) : Res->BindFlags != 0) ||
            (Res->BindFlags & ~AllowedBindFlags) != 0 || Res->IsShared || Res->IsPrimary ||
            (pCreateResource->SampleDesc.Count != 1U && !Res->MsaaSamples))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        if (IsDepth)
            Res->BytesPerPixel = 4U; /* Physical Z plane, with a separate S8 plane. */
    }

    if (Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
        Res->Dimension == D3D11DDIRESOURCE_BUFFEREX)
    {
        UINT Width = 0;
        if (pCreateResource->pMipInfoList != NULL)
        {
            Width = pCreateResource->pMipInfoList[0].TexelWidth;
            if (Width == 0)
                Width = pCreateResource->pMipInfoList[0].PhysicalWidth;
        }
        if (Width == 0)
            Width = 16;

        Res->MipLevels = 1;
        Res->ArraySize = 1;
        Res->SubresourceCount = 1;
        Res->ByteSize = Width;
        Res->Subresources = &Res->InlineSubresource;
        Res->InlineSubresource.Offset = 0;
        Res->InlineSubresource.Width = Width;
        Res->InlineSubresource.Height = 1;
        Res->InlineSubresource.Depth = 1;
        Res->InlineSubresource.RowPitch = Width;
        Res->InlineSubresource.SlicePitch = Width;
        Res->PitchAlignedForRtv = (!Res->IsBlockCompressed) &&
                                  Ps4IsPitchAlignedForCb(Width, Res->BytesPerPixel);
        Offset = Ps4AlignUpU32(Width, PS4_D3D11_SURFACE_ALIGN);
    }
    else
    {
        PS4_GFX7_MIP_LEVEL NativeLevels[PS4_GFX7_MIP_MAX_LEVELS];
        ULONG NativeSpan;
        ULONG BcPitch, BcSpan;

        MipLevels = pCreateResource->MipLevels ? pCreateResource->MipLevels : 1U;
        ArraySize = pCreateResource->ArraySize ? pCreateResource->ArraySize : 1U;
        SubCount = MipLevels * ArraySize;
        Res->MipLevels = MipLevels;
        Res->ArraySize = ArraySize;
        if (Ps4UseNativeMips(Res, pCreateResource, IsDepth, NativeLevels, &NativeSpan))
            Ps4SetNativeMips(Res, pCreateResource->pMipInfoList[0].TexelWidth,
                             pCreateResource->pMipInfoList[0].TexelHeight, NativeSpan);
        Res->BcTiled = Res->IsBlockCompressed &&
            (Res->Dimension == D3D10DDIRESOURCE_TEXTURE2D ||
             Res->Dimension == D3D10DDIRESOURCE_TEXTURECUBE) &&
            MipLevels == 1U && !Res->IsPrimary && Res->MiscFlags == 0U &&
            (((Res->Usage == D3D10_DDI_USAGE_IMMUTABLE || Res->Usage == D3D10_DDI_USAGE_DEFAULT) &&
              Res->MapFlags == 0U) || Res->Usage == D3D10_DDI_USAGE_DYNAMIC) &&
            Res->BindFlags == D3D10_DDI_BIND_SHADER_RESOURCE &&
            pCreateResource->SampleDesc.Count == 1U && pCreateResource->pMipInfoList != NULL &&
            Ps4Gfx7BcLayout(pCreateResource->pMipInfoList[0].TexelWidth,
                            pCreateResource->pMipInfoList[0].TexelHeight,
                            Res->BytesPerPixel, &BcPitch, &BcSpan);
        if (Res->IsBlockCompressed && Res->NativeMips)
            Res->BcTiled = TRUE;
        Res->BcExpanded = Res->IsBlockCompressed &&
            (Res->Ps4Format == PS4_3D_FMT_BC1_UNORM || Res->Ps4Format == PS4_3D_FMT_BC1_SRGB ||
             Res->Ps4Format == PS4_3D_FMT_BC2_UNORM || Res->Ps4Format == PS4_3D_FMT_BC2_SRGB ||
             Res->Ps4Format == PS4_3D_FMT_BC3_UNORM || Res->Ps4Format == PS4_3D_FMT_BC3_SRGB) &&
            (Res->Dimension == D3D10DDIRESOURCE_TEXTURE2D ||
             Res->Dimension == D3D10DDIRESOURCE_TEXTURECUBE) &&
            !Res->BcTiled && !Res->IsPrimary &&
            (ArraySize == 1U || Res->Dimension == D3D10DDIRESOURCE_TEXTURECUBE) &&
            Res->BindFlags == D3D10_DDI_BIND_SHADER_RESOURCE;
        if (Res->BcExpanded)
            Res->BcTiled = FALSE;
        Res->SubresourceCount = SubCount;
        if (SubCount == 1)
        {
            Res->Subresources = &Res->InlineSubresource;
        }
        else
        {
            Res->Subresources = (PS4_D3D11_SUBRESOURCE *)Ps4Alloc(
                (SIZE_T)SubCount * sizeof(PS4_D3D11_SUBRESOURCE));
            if (Res->Subresources == NULL)
            {
                Ps4SetError(Dev, E_OUTOFMEMORY);
                return;
            }
        }

        /*
         * Mip-major layout: all array slices / cube faces of mip level m are
         * laid out contiguously with uniform stride SlicePitch (256B aligned)
         * so CIK SQ_RSRC_IMG_1D_ARRAY / 2D_ARRAY / CUBE descriptors can sample
         * any FirstArraySlice..ArraySize slice range directly for non-MSAA textures.
         */
        for (m = 0; m < MipLevels; ++m)
        {
            UINT w = 1, h = 1, d = 1;
            UINT RowPitch;
            UINT SlicePitch;

            if (pCreateResource->pMipInfoList != NULL)
            {
                w = pCreateResource->pMipInfoList[m].TexelWidth;
                h = pCreateResource->pMipInfoList[m].TexelHeight;
                d = pCreateResource->pMipInfoList[m].TexelDepth;
            }
            if (w == 0) w = 1;
            /* Small levels still hold whole pairs of texels. */
            if (Ps4DxgiIsPacked422(Res->DxgiFormat)) w = Ps4AlignUpU32(w, 2U);
            if (Res->Dimension == D3D10DDIRESOURCE_TEXTURE1D || h == 0) h = 1;
            if (Res->Dimension != D3D10DDIRESOURCE_TEXTURE3D || d == 0) d = 1;

            if (Res->MsaaSamples)
            {
                RowPitch = MsaaPitch;
                SlicePitch = MsaaBytes;
            }
            else if (Res->NativeMip2d || Res->NativeMips)
            {
                /* The slices of a level are padded to a power of two. */
                Offset = NativeLevels[m].Offset;
                RowPitch = NativeLevels[m].PitchBytes;
                SlicePitch = NativeLevels[m].SliceBytes;
            }
            else if (Res->BcExpanded)
            {
                RowPitch = Ps4AlignUpU32(w * 4U, PS4_D3D11_SURFACE_ALIGN);
                SlicePitch = Ps4AlignUpU32(RowPitch * h, PS4_D3D11_SURFACE_ALIGN);
                Offset = Ps4AlignUpU32(Offset, PS4_D3D11_SURFACE_ALIGN);
            }
            else if (Res->BcTiled)
            {
                RowPitch = BcPitch;
                SlicePitch = BcSpan;
            }
            else
            {
                RowPitch = Ps4AlignTextureRowPitch(w, Res->BytesPerPixel, Res->IsBlockCompressed);
                SlicePitch = Res->DxgiFormat == DXGI_FORMAT_NV12 ? RowPitch * (h + h / 2) :
                    Ps4CalcSubresourceSlicePitch(
                    w, h, RowPitch, Res->BytesPerPixel,
                    Res->DxgiFormat, Res->Ps4Format, IsDepth, Res->IsBlockCompressed);
                SlicePitch = Ps4AlignUpU32(SlicePitch, PS4_D3D11_SURFACE_ALIGN);
                Offset = Ps4AlignUpU32(Offset, PS4_D3D11_SURFACE_ALIGN);
            }

            {
                UINT64 Limit = (UINT64)UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U);
                UINT64 End;
                if (!Ps4Gfx7ArraySpan(Offset, SlicePitch, ArraySize, d, &End) ||
                    End > Limit)
                {
                    if (Res->Subresources != &Res->InlineSubresource)
                        Ps4Free(Res->Subresources);
                    Res->Subresources = NULL;
                    Ps4SetError(Dev, E_OUTOFMEMORY);
                    return;
                }
            }

            for (a = 0; a < ArraySize; ++a)
            {
                UINT SubIdx = m + a * MipLevels;
                PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[SubIdx];

                Sub->Offset = Offset;
                Sub->Width = w;
                Sub->Height = h;
                Sub->Depth = d;
                Sub->RowPitch = RowPitch;
                Sub->SlicePitch = SlicePitch;

                Offset += SlicePitch * d;
            }
        }
        if (Res->NativeMip2d || Res->NativeMips)
            Offset = NativeSpan;
        if (!Ps4PlaceDepthPlanes(Dev, Res, &Offset))
        {
            if (Res->Subresources != &Res->InlineSubresource)
                Ps4Free(Res->Subresources);
            Res->Subresources = NULL;
            Ps4SetError(Dev, E_OUTOFMEMORY);
            return;
        }
        Res->ByteSize = Offset;
        Ps4PlaceHtile(Dev, Res, &Offset);
        if (Res->BcTiled && Res->Usage == D3D10_DDI_USAGE_DYNAMIC)
        {
            Res->BcShadow = (BYTE *)Ps4Alloc(Offset);
            if (Res->BcShadow == NULL)
            {
                if (Res->Subresources != &Res->InlineSubresource)
                    Ps4Free(Res->Subresources);
                Res->Subresources = NULL;
                Ps4SetError(Dev, E_OUTOFMEMORY);
                return;
            }
        }
        Res->PitchAlignedForRtv = (!Res->IsBlockCompressed) &&
                                  Ps4IsPitchAlignedForCb(
                                      Res->Subresources[0].RowPitch, Res->BytesPerPixel);
    }

    PreferLocal = Ps4TexturePrefersVram(Dev, Res, IsDepth);

    /*
     * Single-mip single-slice 2D BGRA8/BGRX8 surfaces use SOFTGPU_ALLOCATION_PRIVATE_DATA
     * so they are directly compatible with WDDM Present, GDI, and DWM shared surface
     * validation (SoftGpuDdiCreateAllocation / SoftGpuValidateSurfaceOpen).
     */
    if (!PreferLocal && !IsDepth && !Res->MsaaSamples &&
        Res->Dimension == D3D10DDIRESOURCE_TEXTURE2D &&
        Res->MipLevels == 1 &&
        Res->ArraySize == 1 &&
        Ps4IsBgraOrBgrxFormat(Res->DxgiFormat, &IsBgrx) &&
        Res->Subresources[0].Width >= 1 &&
        Res->Subresources[0].Width <= 8192 &&
        Res->Subresources[0].Height >= 1 &&
        Res->Subresources[0].Height <= 8192 &&
        Res->Subresources[0].RowPitch <= SOFTGPU_MAX_DISPLAY_PITCH)
    {
        UseSoftGpuPrivate = TRUE;
    }

    ZeroMemory(&AllocInfo, sizeof(AllocInfo));
    ZeroMemory(&Alloc, sizeof(Alloc));

    if (UseSoftGpuPrivate)
    {
        ZeroMemory(&SoftGpuPriv, sizeof(SoftGpuPriv));
        SoftGpuPriv.Width = Res->Subresources[0].Width;
        SoftGpuPriv.Height = Res->Subresources[0].Height;
        SoftGpuPriv.BitsPerPixel = 32;
        SoftGpuPriv.Magic = SOFTGPU_ALLOCATION_PRIVATE_MAGIC;
        SoftGpuPriv.Version = SOFTGPU_ALLOCATION_PRIVATE_VERSION;
        SoftGpuPriv.Pitch = Res->Subresources[0].RowPitch;
        SoftGpuPriv.Format = IsBgrx ? D3DDDIFMT_X8R8G8B8 : D3DDDIFMT_A8R8G8B8;
        SoftGpuPriv.StorageHeight = Res->Subresources[0].Height;
        SoftGpuPriv.PlaneCount = 1;
        SoftGpuPriv.PlaneOffsets[0] = 0;
        SoftGpuPriv.PlanePitches[0] = Res->Subresources[0].RowPitch;

        AllocInfo.pPrivateDriverData = &SoftGpuPriv;
        AllocInfo.PrivateDriverDataSize = sizeof(SoftGpuPriv);
        Res->HasSoftGpuPrivate = TRUE;
        Res->TotalAllocBytes = Ps4AlignUpU32(
            SoftGpuPriv.Pitch * SoftGpuPriv.Height, PS4_D3D11_PAGE_SIZE);
    }
    else
    {
        LinearSize = Ps4AlignUpU32(
            Offset ? Offset : PS4_D3D11_PAGE_SIZE, PS4_D3D11_PAGE_SIZE);
        AllocInfo.pPrivateDriverData = &LinearSize;
        AllocInfo.PrivateDriverDataSize = sizeof(LinearSize);
        if (PreferLocal ||
            (pCreateResource->pPrimaryDesc == NULL && !Res->IsShared &&
             Res->Dimension == D3D10DDIRESOURCE_BUFFER &&
             Res->Usage == D3D10_DDI_USAGE_DEFAULT && Res->MapFlags == 0))
        {
            LinearPrivate.Size = LinearSize;
            LinearPrivate.Magic = SOFTGPU_LINEAR_VRAM_PREFERRED_MAGIC;
            AllocInfo.pPrivateDriverData = &LinearPrivate;
            AllocInfo.PrivateDriverDataSize = sizeof(LinearPrivate);
        }
        Res->TotalAllocBytes = LinearSize;
    }

    if (pCreateResource->pPrimaryDesc != NULL)
    {
        AllocInfo.Flags.Primary = 1;
        AllocInfo.VidPnSourceId = pCreateResource->pPrimaryDesc->VidPnSourceId;
    }

    if (Res->IsShared)
    {
        ZeroMemory(&SharedDesc, sizeof(SharedDesc));
        SharedDesc.Magic = PS4_D3D11_SHARED_DESC_MAGIC;
        SharedDesc.Version = Res->NativeMip2d || Res->NativeMips ? PS4_D3D11_SHARED_DESC_VERSION_NATIVE_MIPS :
                                                                   PS4_D3D11_SHARED_DESC_VERSION;
        SharedDesc.ResourceDimension = (ULONG)Res->Dimension;
        SharedDesc.DxgiFormat = (ULONG)Res->DxgiFormat;
        SharedDesc.Width = Res->Subresources[0].Width;
        SharedDesc.Height = Res->Subresources[0].Height;
        SharedDesc.Depth = Res->Subresources[0].Depth;
        SharedDesc.MipLevels = Res->MipLevels;
        SharedDesc.ArraySize = Res->ArraySize;
        SharedDesc.RowPitch = Res->Subresources[0].RowPitch;
        SharedDesc.ByteSize = Res->ByteSize;
        Alloc.pPrivateDriverData = &SharedDesc;
        Alloc.PrivateDriverDataSize = sizeof(SharedDesc);
    }

    Alloc.hResource = hRTResource.handle;
    Alloc.NumAllocations = 1;
    Alloc.pAllocationInfo = &AllocInfo;

    Hr = Dev->KTCallbacks.pfnAllocateCb(Dev->hRTDevice.handle, &Alloc);
    if (FAILED(Hr))
    {
        if (Res->Subresources != &Res->InlineSubresource)
        {
            Ps4Free(Res->Subresources);
            Res->Subresources = NULL;
        }
        Ps4Free(Res->BcShadow);
        Res->BcShadow = NULL;
        Ps4SetError(Dev, Hr);
        return;
    }

    Res->hKMResource = Alloc.hKMResource;
    Res->hAllocation = AllocInfo.hAllocation;

    if (Ps4WantsRenameRing(Res))
    {
        Res->DynamicRingEnabled = TRUE;
        Res->DynamicSlotIndex = 0;
        Res->DynamicSlotCount = 1;
        Res->DynamicSlotCapacity = ARRAYSIZE(Res->InlineRing);
        Res->DynamicRing = Res->InlineRing;
        Res->DynamicRing[0].hAllocation = Res->hAllocation;
        Res->DynamicRing[0].LastQueuedBatch = 0;
    }

    /* Upload initial subresource data if supplied */
    if (pCreateResource->pInitialDataUP != NULL)
    {
        VOID *BasePtr = NULL;
        Hr = Ps4LockAllocation(Dev, Res->hAllocation, FALSE, TRUE, FALSE, FALSE, &BasePtr);
        if (FAILED(Hr) || BasePtr == NULL)
        {
            Ps4SetError(Dev, FAILED(Hr) ? Hr : E_FAIL);
            return;
        }

        for (m = 0; m < Res->SubresourceCount; ++m)
        {
            const D3D10_DDIARG_SUBRESOURCE_UP *Init = &pCreateResource->pInitialDataUP[m];
            const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[m];
            BYTE *DstBase = (BYTE *)BasePtr + Sub->Offset;
            const BYTE *SrcBase = (const BYTE *)Init->pSysMem;
            UINT z, y;

            if (SrcBase == NULL)
                continue;

            if (Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
                Res->Dimension == D3D11DDIRESOURCE_BUFFEREX)
            {
                memcpy(DstBase, SrcBase, Sub->Width);
            }
            else
            {
                UINT ElemsX = Res->IsBlockCompressed ? ((Sub->Width + 3U) / 4U) : Sub->Width;
                UINT ElemsY = Res->IsBlockCompressed ? ((Sub->Height + 3U) / 4U) : Sub->Height;
                UINT RowBytes;
                UINT SrcPitch;
                UINT SrcSlicePitch;

                if (ElemsX == 0) ElemsX = 1;
                if (ElemsY == 0) ElemsY = 1;
                RowBytes = ElemsX * Res->BytesPerPixel;
                SrcPitch = Init->SysMemPitch ? Init->SysMemPitch : RowBytes;
                SrcSlicePitch = Init->SysMemSlicePitch ? Init->SysMemSlicePitch : (SrcPitch * ElemsY);

                if (RowBytes > Sub->RowPitch)
                    RowBytes = Sub->RowPitch;

                for (z = 0; z < Sub->Depth; ++z)
                {
                    const BYTE *SrcSlice = SrcBase + (SIZE_T)z * SrcSlicePitch;
                    BYTE *DstSlice = DstBase + (SIZE_T)z * Sub->SlicePitch;
                    if (Res->DepthTiled)
                    {
                        PS4_DEPTH_SLICE Dst, Src;

                        Ps4GetDepthSlice(Res, Sub, BasePtr, &Dst);
                        Ps4GetDepthSource(Res, SrcSlice, Init->SysMemPitch, Sub->Width, &Src);
                        Ps4CopyDepthTexels(&Dst, 0, 0, &Src, 0, 0, Sub->Width, Sub->Height);
                    }
                    else if (Res->BcExpanded)
                        Ps4ExpandBc123Blocks(DstSlice, Sub->RowPitch, 0, 0,
                                           Sub->Width, Sub->Height, SrcSlice, SrcPitch,
                                           ElemsX, ElemsY, Res->Ps4Format);
                    else if (Res->BcTiled)
                        Ps4UploadBcBlocks(DstSlice, Sub->RowPitch, 0, 0, SrcSlice,
                                          SrcPitch, ElemsX, ElemsY, Res->BytesPerPixel);
                    else
                    {
                        for (y = 0; y < ElemsY; ++y)
                            memcpy(DstSlice + (SIZE_T)y * Sub->RowPitch,
                                   SrcSlice + (SIZE_T)y * SrcPitch, RowBytes);
                    }
                }
            }
        }

        Ps4UnlockAllocation(Dev, Res->hAllocation);
    }
}

/* Rebuilds the native mip layout of a shared texture whose format and dimension are set. */
static HRESULT
Ps4OpenNativeMips(PS4_D3D11_RESOURCE *Res, const PS4_D3D11_SHARED_RESOURCE_DESC *Desc)
{
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_D3D11_SUBRESOURCE *Subresources = &Res->InlineSubresource;
    ULONG Span;
    UINT m, a;

    Res->MipLevels = Desc->MipLevels;
    Res->ArraySize = Desc->ArraySize;
    if (!Ps4NativeMipLayout(Res, Desc->Width, Desc->Height, Desc->Depth, Levels, &Span) || Span != Desc->ByteSize ||
        Span > UINT_MAX - (PS4_D3D11_PAGE_SIZE - 1U))
        return E_INVALIDARG;
    if (Res->MipLevels * Res->ArraySize > 1U)
    {
        Subresources = (PS4_D3D11_SUBRESOURCE *)Ps4Alloc(
            (SIZE_T)Res->MipLevels * Res->ArraySize * sizeof(*Subresources));
        if (Subresources == NULL)
            return E_OUTOFMEMORY;
    }
    Res->Subresources = Subresources;
    Res->SubresourceCount = Res->MipLevels * Res->ArraySize;
    for (m = 0; m < Res->MipLevels; ++m)
        for (a = 0; a < Res->ArraySize; ++a)
        {
            PS4_D3D11_SUBRESOURCE *Sub = &Subresources[m + a * Res->MipLevels];

            Sub->Offset = Levels[m].Offset + a * Levels[m].SliceBytes;
            Sub->Width = max(1U, Desc->Width >> m);
            Sub->Height = Res->Dimension == D3D10DDIRESOURCE_TEXTURE1D ? 1U : max(1U, Desc->Height >> m);
            Sub->Depth = Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D ? max(1U, Desc->Depth >> m) : 1U;
            Sub->RowPitch = Levels[m].PitchBytes;
            Sub->SlicePitch = Levels[m].SliceBytes;
        }
    Ps4SetNativeMips(Res, Desc->Width, Desc->Height, Span);
    Res->ByteSize = Span;
    Res->TotalAllocBytes = Ps4AlignUpU32(Span, PS4_D3D11_PAGE_SIZE);
    Res->PitchAlignedForRtv = !Res->IsBlockCompressed &&
                              Ps4IsPitchAlignedForCb(Subresources[0].RowPitch, Res->BytesPerPixel);
    if (Res->IsBlockCompressed)
        Res->BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE;
    return S_OK;
}

static VOID APIENTRY
Ps4OpenResource(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_OPENRESOURCE *pOpenResource,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;
    const D3DDDI_OPENALLOCATIONINFO *OpenInfo;
    const SOFTGPU_ALLOCATION_PRIVATE_DATA *SoftGpuPriv = NULL;
    const PS4_D3D11_SHARED_RESOURCE_DESC *SharedDesc = NULL;

    if (Dev == NULL || Res == NULL || pOpenResource == NULL ||
        pOpenResource->NumAllocations == 0 ||
        pOpenResource->pOpenAllocationInfo == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    OpenInfo = &pOpenResource->pOpenAllocationInfo[0];

    ZeroMemory(Res, sizeof(*Res));
    Res->hRTResource = hRTResource;
    Res->hKMResource = pOpenResource->hKMResource.handle;
    Res->hAllocation = OpenInfo->hAllocation;
    Res->Usage = D3D10_DDI_USAGE_DEFAULT;
    Res->BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE | D3D10_DDI_BIND_RENDER_TARGET;
    Res->MiscFlags = D3D10_DDI_RESOURCE_MISC_SHARED;
    Res->IsShared = TRUE;
    Res->IsOpened = TRUE;
    Res->Subresources = &Res->InlineSubresource;

    if (OpenInfo->pPrivateDriverData != NULL &&
        OpenInfo->PrivateDriverDataSize >= SOFTGPU_ALLOCATION_PRIVATE_VERSION_1_SIZE)
    {
        const SOFTGPU_ALLOCATION_PRIVATE_DATA *Candidate =
            (const SOFTGPU_ALLOCATION_PRIVATE_DATA *)OpenInfo->pPrivateDriverData;
        if (Candidate->Magic == SOFTGPU_ALLOCATION_PRIVATE_MAGIC &&
            Candidate->Version >= SOFTGPU_ALLOCATION_PRIVATE_VERSION_1 &&
            Candidate->Version <= SOFTGPU_ALLOCATION_PRIVATE_VERSION)
        {
            SoftGpuPriv = Candidate;
        }
    }

    if (pOpenResource->pPrivateDriverData != NULL &&
        pOpenResource->PrivateDriverDataSize >= sizeof(PS4_D3D11_SHARED_RESOURCE_DESC))
    {
        const PS4_D3D11_SHARED_RESOURCE_DESC *Candidate =
            (const PS4_D3D11_SHARED_RESOURCE_DESC *)pOpenResource->pPrivateDriverData;
        if (Candidate->Magic == PS4_D3D11_SHARED_DESC_MAGIC &&
            (Candidate->Version == PS4_D3D11_SHARED_DESC_VERSION ||
             Candidate->Version == PS4_D3D11_SHARED_DESC_VERSION_NATIVE_MIPS))
        {
            SharedDesc = Candidate;
        }
    }

    if (SoftGpuPriv != NULL)
    {
        UINT Width = SoftGpuPriv->Width ? SoftGpuPriv->Width : 1U;
        UINT Height = SoftGpuPriv->Height ? SoftGpuPriv->Height : 1U;
        UINT Bpp = (SoftGpuPriv->BitsPerPixel >= 8U) ? (SoftGpuPriv->BitsPerPixel / 8U) : 4U;
        UINT MinPitch = Width * Bpp;
        UINT Pitch = MinPitch;
        UINT StorageHeight = Height;
        DXGI_FORMAT Fmt = (SoftGpuPriv->Format == D3DDDIFMT_X8R8G8B8)
            ? DXGI_FORMAT_B8G8R8X8_UNORM
            : DXGI_FORMAT_B8G8R8A8_UNORM;

        if (SoftGpuPriv->Version >= SOFTGPU_ALLOCATION_PRIVATE_VERSION_2 &&
            OpenInfo->PrivateDriverDataSize >= SOFTGPU_ALLOCATION_PRIVATE_VERSION_2_SIZE)
        {
            if (SoftGpuPriv->Pitch >= MinPitch)
                Pitch = SoftGpuPriv->Pitch;
            if (SoftGpuPriv->StorageHeight >= Height)
                StorageHeight = SoftGpuPriv->StorageHeight;
        }
        else if (SoftGpuPriv->Pitch >= MinPitch &&
                 SoftGpuPriv->Pitch <= SOFTGPU_MAX_DISPLAY_PITCH)
        {
            Pitch = SoftGpuPriv->Pitch;
        }

        if (SharedDesc != NULL && SharedDesc->DxgiFormat != DXGI_FORMAT_UNKNOWN)
            Fmt = (DXGI_FORMAT)SharedDesc->DxgiFormat;

        Res->Dimension = D3D10DDIRESOURCE_TEXTURE2D;
        Res->DxgiFormat = Fmt;
        Res->Ps4Format = Ps4DxgiToTextureFormat(Dev, Fmt);
        Res->BytesPerPixel = Bpp;
        Res->MipLevels = 1;
        Res->ArraySize = 1;
        Res->SubresourceCount = 1;
        Res->HasSoftGpuPrivate = TRUE;
        Res->InlineSubresource.Offset = 0;
        Res->InlineSubresource.Width = Width;
        Res->InlineSubresource.Height = Height;
        Res->InlineSubresource.Depth = 1;
        Res->InlineSubresource.RowPitch = Pitch;
        Res->InlineSubresource.SlicePitch = Pitch * Height;
        Res->ByteSize = Pitch * StorageHeight;
        Res->TotalAllocBytes = Ps4AlignUpU32(Res->ByteSize, PS4_D3D11_PAGE_SIZE);
        Res->PitchAlignedForRtv = Ps4IsPitchAlignedForCb(Pitch, Bpp);
    }
    else if (SharedDesc != NULL)
    {
        UINT BaseWidth = SharedDesc->Width ? SharedDesc->Width : 1U;
        UINT BaseHeight = SharedDesc->Height ? SharedDesc->Height : 1U;
        UINT BaseDepth = SharedDesc->Depth ? SharedDesc->Depth : 1U;
        UINT MipLevels = SharedDesc->MipLevels ? SharedDesc->MipLevels : 1U;
        UINT ArraySize = SharedDesc->ArraySize ? SharedDesc->ArraySize : 1U;
        BOOL IsDepth;

        Res->Dimension = (D3D10DDIRESOURCE_TYPE)SharedDesc->ResourceDimension;
        Res->DxgiFormat = (DXGI_FORMAT)SharedDesc->DxgiFormat;
        Res->Ps4Format = Ps4DxgiToTextureFormat(Dev, Res->DxgiFormat);
        if (Res->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Res->BytesPerPixel = Ps4DxgiFormatBpp(Res->DxgiFormat);
        Res->IsBlockCompressed = Ps4DxgiIsBlockCompressed(Res->DxgiFormat);
        IsDepth = Ps4IsDepthFormat(Res->DxgiFormat);
        if (IsDepth)
            Res->BindFlags = D3D10_DDI_BIND_SHADER_RESOURCE | D3D10_DDI_BIND_DEPTH_STENCIL;
        Res->DepthTiled = IsDepth;
        if (SharedDesc->Version == PS4_D3D11_SHARED_DESC_VERSION_NATIVE_MIPS)
        {
            HRESULT Hr = Ps4OpenNativeMips(Res, SharedDesc);
            if (FAILED(Hr))
                Ps4SetError(Dev, Hr);
            return;
        }

        if (Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
            Res->Dimension == D3D11DDIRESOURCE_BUFFEREX)
        {
            Res->MipLevels = 1;
            Res->ArraySize = 1;
            Res->SubresourceCount = 1;
            Res->Subresources = &Res->InlineSubresource;
            Res->InlineSubresource.Offset = 0;
            Res->InlineSubresource.Width = BaseWidth;
            Res->InlineSubresource.Height = 1;
            Res->InlineSubresource.Depth = 1;
            Res->InlineSubresource.RowPitch = BaseWidth;
            Res->InlineSubresource.SlicePitch = BaseWidth;
            Res->ByteSize = SharedDesc->ByteSize ? SharedDesc->ByteSize : BaseWidth;
            Res->TotalAllocBytes = Ps4AlignUpU32(Res->ByteSize, PS4_D3D11_PAGE_SIZE);
            Res->PitchAlignedForRtv = (!Res->IsBlockCompressed) &&
                                      Ps4IsPitchAlignedForCb(BaseWidth, Res->BytesPerPixel);
        }
        else
        {
            UINT SubCount;
            UINT Offset = 0;
            UINT a, m;

            if (MipLevels > 16U)
                MipLevels = 16U;
            if (ArraySize > 2048U)
                ArraySize = 2048U;
            SubCount = MipLevels * ArraySize;

            Res->MipLevels = MipLevels;
            Res->ArraySize = ArraySize;
            Res->SubresourceCount = SubCount;
            if (SubCount == 1U)
            {
                Res->Subresources = &Res->InlineSubresource;
            }
            else
            {
                Res->Subresources = (PS4_D3D11_SUBRESOURCE *)Ps4Alloc(
                    (SIZE_T)SubCount * sizeof(PS4_D3D11_SUBRESOURCE));
                if (Res->Subresources == NULL)
                {
                    Res->Subresources = &Res->InlineSubresource;
                    Res->SubresourceCount = 1;
                    Ps4SetError(Dev, E_OUTOFMEMORY);
                    return;
                }
            }

            for (m = 0; m < MipLevels; ++m)
            {
                UINT w = (BaseWidth >> m);
                UINT h = (Res->Dimension == D3D10DDIRESOURCE_TEXTURE1D) ? 1U : (BaseHeight >> m);
                UINT d = (Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D) ? (BaseDepth >> m) : 1U;
                UINT ElemsX;
                UINT RowPitch;
                UINT SlicePitch;

                if (w == 0U) w = 1U;
                if (h == 0U) h = 1U;
                if (d == 0U) d = 1U;

                ElemsX = Res->IsBlockCompressed ? ((w + 3U) / 4U) : w;
                if (ElemsX == 0U) ElemsX = 1U;

                if (m == 0U && SharedDesc->RowPitch >= ElemsX * Res->BytesPerPixel)
                    RowPitch = SharedDesc->RowPitch;
                else
                    RowPitch = Ps4AlignTextureRowPitch(w, Res->BytesPerPixel, Res->IsBlockCompressed);

                SlicePitch = Ps4CalcSubresourceSlicePitch(
                    w, h, RowPitch, Res->BytesPerPixel,
                    Res->DxgiFormat, Res->Ps4Format, IsDepth, Res->IsBlockCompressed);
                SlicePitch = Ps4AlignUpU32(SlicePitch, PS4_D3D11_SURFACE_ALIGN);

                Offset = Ps4AlignUpU32(Offset, PS4_D3D11_SURFACE_ALIGN);
                for (a = 0; a < ArraySize; ++a)
                {
                    UINT SubIdx = m + a * MipLevels;
                    PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[SubIdx];

                    Sub->Offset = Offset;
                    Sub->Width = w;
                    Sub->Height = h;
                    Sub->Depth = d;
                    Sub->RowPitch = RowPitch;
                    Sub->SlicePitch = SlicePitch;

                    Offset += SlicePitch * d;
                }
            }

            Res->ByteSize = (SharedDesc->ByteSize > Offset) ? SharedDesc->ByteSize : Offset;
            Res->TotalAllocBytes = Ps4AlignUpU32(Res->ByteSize, PS4_D3D11_PAGE_SIZE);
            Res->PitchAlignedForRtv = (!Res->IsBlockCompressed) &&
                                      Ps4IsPitchAlignedForCb(
                                          Res->Subresources[0].RowPitch, Res->BytesPerPixel);
        }
    }
    else if (OpenInfo->pPrivateDriverData != NULL &&
             OpenInfo->PrivateDriverDataSize >= sizeof(UINT))
    {
        UINT LinearSize = *(const UINT *)OpenInfo->pPrivateDriverData;
        if (LinearSize == 0)
            LinearSize = PS4_D3D11_PAGE_SIZE;

        Res->Dimension = D3D10DDIRESOURCE_BUFFER;
        Res->DxgiFormat = DXGI_FORMAT_UNKNOWN;
        Res->Ps4Format = PS4_3D_FMT_UNKNOWN;
        Res->BytesPerPixel = 1;
        Res->MipLevels = 1;
        Res->ArraySize = 1;
        Res->SubresourceCount = 1;
        Res->InlineSubresource.Offset = 0;
        Res->InlineSubresource.Width = LinearSize;
        Res->InlineSubresource.Height = 1;
        Res->InlineSubresource.Depth = 1;
        Res->InlineSubresource.RowPitch = LinearSize;
        Res->InlineSubresource.SlicePitch = LinearSize;
        Res->ByteSize = LinearSize;
        Res->TotalAllocBytes = Ps4AlignUpU32(LinearSize, PS4_D3D11_PAGE_SIZE);
        Res->PitchAlignedForRtv = FALSE;
    }
    else
    {
        Ps4SetError(Dev, E_INVALIDARG);
    }
}

/* The slots that a resource gets without a look at the memory of the other ones. */
static UINT
Ps4FreeRenameSlots(const PS4_D3D11_RESOURCE *Res)
{
    return Res->Dimension != D3D10DDIRESOURCE_BUFFER && Res->Dimension != D3D11DDIRESOURCE_BUFFEREX &&
           Res->TotalAllocBytes > PS4_D3D11_DYNAMIC_TEXTURE_SMALL ? 1U : PS4_D3D11_DYNAMIC_RING_SIZE;
}

/* The caller has submitted every command that uses a slot. The runtime owns slot 0. */
static VOID
Ps4DestroyRenameSlots(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res)
{
    D3DKMT_HANDLE Handles[32];
    UINT i, Count = 0;

    for (i = 1; i < Res->DynamicSlotCount; ++i)
    {
        Handles[Count++] = Res->DynamicRing[i].hAllocation;
        if (Count == ARRAYSIZE(Handles) || i + 1U == Res->DynamicSlotCount)
        {
            D3DDDICB_DEALLOCATE Dealloc;

            ZeroMemory(&Dealloc, sizeof(Dealloc));
            Dealloc.NumAllocations = Count;
            Dealloc.HandleList = Handles;
            if (Dev->KTCallbacks.pfnDeallocateCb != NULL)
                (VOID)Dev->KTCallbacks.pfnDeallocateCb(Dev->hRTDevice.handle, &Dealloc);
            Count = 0;
        }
    }
    if (Res->DynamicSlotCount > Ps4FreeRenameSlots(Res))
        Dev->RenameBytes -= (Res->DynamicSlotCount - Ps4FreeRenameSlots(Res)) * Res->TotalAllocBytes;
    if (Res->DynamicRing != Res->InlineRing)
        Ps4Free(Res->DynamicRing);
    Res->DynamicRing = Res->InlineRing;
    Res->DynamicSlotCapacity = ARRAYSIZE(Res->InlineRing);
    Res->DynamicSlotIndex = 0;
    Res->DynamicSlotCount = 1;
}

static VOID APIENTRY
Ps4DestroyResource(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Res == NULL)
        return;

    /* Flush any pending commands that still reference this resource or its dynamic ring */
    if (Dev->CommandOffset > 0)
    {
        BOOL NeedFlush = (Res->LastQueuedBatch == Dev->CurrentBatch);
        if (!NeedFlush && Res->DynamicRingEnabled)
        {
            for (i = 0; i < Res->DynamicSlotCount; ++i)
            {
                if (Res->DynamicRing[i].LastQueuedBatch == Dev->CurrentBatch)
                {
                    NeedFlush = TRUE;
                    break;
                }
            }
        }
        if (NeedFlush)
        {
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DESTROY, 1);
            (VOID)Ps4FlushCommandBuffer(Dev);
        }
    }

    if (Res->IsMapped && Res->MappedAllocation != 0)
    {
        Ps4UnlockAllocation(Dev, Res->MappedAllocation);
        Res->IsMapped = FALSE;
        Res->MapRefCount = 0;
        Res->MappedPtr = NULL;
        Res->MappedAllocation = 0;
    }

    /* Unbind dangling references in device state */
    for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
        if (Dev->SoTargets[i] == Res)
        {
            Dev->SoTargets[i] = NULL;
            Dev->SoOffsetBytes[i] = 0;
        }
    Ps4DeallocateStandalone(Dev, Res->hSoCursor);
    Res->hSoCursor = 0;
    for (i = 0; i < PS4_D3D11_MAX_VBS; ++i)
        if (Dev->VertexBuffers[i] == Res) Dev->VertexBuffers[i] = NULL;
    if (Dev->IndexBuffer == Res)
        Dev->IndexBuffer = NULL;
    for (i = 0; i < PS4_D3D11_MAX_CBS; ++i)
    {
        if (Dev->VsConstantBuffers[i] == Res) Dev->VsConstantBuffers[i] = NULL;
        if (Dev->GsConstantBuffers[i] == Res) Dev->GsConstantBuffers[i] = NULL;
        if (Dev->HsConstantBuffers[i] == Res) Dev->HsConstantBuffers[i] = NULL;
        if (Dev->DsConstantBuffers[i] == Res) Dev->DsConstantBuffers[i] = NULL;
        if (Dev->PsConstantBuffers[i] == Res) Dev->PsConstantBuffers[i] = NULL;
        if (Dev->CsConstantBuffers[i] == Res) Dev->CsConstantBuffers[i] = NULL;
    }

    if (Res->DynamicRingEnabled)
        Ps4DestroyRenameSlots(Dev, Res);

    /* Deallocate primary resource allocation via runtime resource handle */
    if (Res->hRTResource.handle != NULL && Dev->KTCallbacks.pfnDeallocateCb != NULL)
    {
        D3DDDICB_DEALLOCATE Dealloc;
        ZeroMemory(&Dealloc, sizeof(Dealloc));
        Dealloc.hResource = Res->hRTResource.handle;
        (VOID)Dev->KTCallbacks.pfnDeallocateCb(Dev->hRTDevice.handle, &Dealloc);
    }
    else if (Res->hAllocation != 0)
    {
        Ps4DeallocateStandalone(Dev, Res->hAllocation);
    }

    if (Res->Subresources != NULL && Res->Subresources != &Res->InlineSubresource)
        Ps4Free(Res->Subresources);
    Ps4Free(Res->BcShadow);

    Res->BcShadow = NULL;
    Res->Subresources = NULL;
    Res->hAllocation = 0;
    Res->hKMResource = 0;
}

/* Add a slot after the current one, where the next discard looks. FALSE: at a limit. */
static BOOL
Ps4AddRenameSlot(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res)
{
    const UINT Count = Res->DynamicSlotCount;
    const UINT Slot = Res->DynamicSlotIndex + 1U;
    const BOOL Extra = Count >= Ps4FreeRenameSlots(Res);
    D3DKMT_HANDLE NewAllocation = 0;

    if ((Extra && Dev->RenameBytes + Res->TotalAllocBytes > PS4_D3D11_DYNAMIC_DEVICE_BYTES) ||
        (Count >= PS4_D3D11_DYNAMIC_RING_SIZE &&
         (Count >= PS4_D3D11_DYNAMIC_RING_MAX_SLOTS ||
          Res->TotalAllocBytes > PS4_D3D11_DYNAMIC_RING_MAX_BYTES / (Count + 1U))))
        return FALSE;

    if (Count == Res->DynamicSlotCapacity)
    {
        PS4_D3D11_DYNAMIC_SLOT *Ring = Ps4Alloc((SIZE_T)Count * 2U * sizeof(*Ring));

        if (Ring == NULL)
            return FALSE;
        memcpy(Ring, Res->DynamicRing, Count * sizeof(*Ring));
        if (Res->DynamicRing != Res->InlineRing)
            Ps4Free(Res->DynamicRing);
        Res->DynamicRing = Ring;
        Res->DynamicSlotCapacity = Count * 2U;
    }

    if (FAILED(Ps4AllocateStandaloneLinear(Dev, Res->TotalAllocBytes, &NewAllocation, NULL)))
        return FALSE;
    memmove(&Res->DynamicRing[Slot + 1U], &Res->DynamicRing[Slot],
            (Count - Slot) * sizeof(*Res->DynamicRing));
    Res->DynamicRing[Slot].hAllocation = NewAllocation;
    Res->DynamicRing[Slot].LastQueuedBatch = 0;
    Res->DynamicSlotCount = Count + 1U;
    if (Extra)
        Dev->RenameBytes += Res->TotalAllocBytes;
    Ps4UmdStatsAdd(PS4_UMD_STAT_RENAME_SLOTS, 1);
    return TRUE;
}

/*
 * Lock an allocation whose old content nobody needs and make it the current one. Neither
 * queued commands nor the GPU may still use it. Take the oldest slot if it is idle, else a
 * new one; submit commands and wait only when the ring cannot grow. A failure changes nothing
 * that the program can see.
 */
static HRESULT
Ps4LockDiscardSlot(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, BOOL DoNotWait,
                   UINT Reason, VOID **OutData)
{
    UINT Slot = Res->DynamicSlotIndex;
    HRESULT Hr;

    /* No command has used the current slot since its last discard. */
    if (Res->DynamicRing[Slot].LastQueuedBatch == 0)
        return Ps4LockAllocation(Dev, Res->hAllocation, FALSE, TRUE, DoNotWait, FALSE, OutData);

    Slot = (Slot + 1U) % Res->DynamicSlotCount;
    Hr = PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
    if (Res->DynamicRing[Slot].LastQueuedBatch != Dev->CurrentBatch)
        Hr = Ps4LockAllocation(Dev, Res->DynamicRing[Slot].hAllocation, FALSE, TRUE, TRUE, FALSE, OutData);
    if (Ps4IsWasStillDrawing(Hr))
    {
        if (Ps4AddRenameSlot(Dev, Res))
            Slot = Res->DynamicSlotIndex + 1U;
        else if (Dev->CommandOffset > 0 &&
                 Res->DynamicRing[Slot].LastQueuedBatch == Dev->CurrentBatch)
        {
            Ps4UmdStatsAdd(Reason, 1);
            Hr = Ps4FlushCommandBuffer(Dev);
            if (FAILED(Hr))
                return Hr;
        }
        Hr = Ps4LockAllocation(Dev, Res->DynamicRing[Slot].hAllocation, FALSE, TRUE, DoNotWait, FALSE, OutData);
    }
    if (FAILED(Hr))
        return Hr;

    Res->DynamicSlotIndex = Slot;
    Res->DynamicRing[Slot].LastQueuedBatch = 0;
    Res->hAllocation = Res->DynamicRing[Slot].hAllocation;
    Res->LastQueuedBatch = 0;
    return Hr;
}

static VOID APIENTRY
Ps4ResourceMap(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hResource,
    UINT Subresource,
    D3D10_DDI_MAP MapType,
    UINT MapFlags,
    D3D10DDI_MAPPED_SUBRESOURCE *pMappedResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;
    const PS4_D3D11_SUBRESOURCE *Sub;
    BOOL DoNotWait = ((MapFlags & PS4_D3D10_MAP_FLAG_DONOTWAIT) != 0);
    BOOL ReadOnly = (MapType == D3D10_DDI_MAP_READ);
    BOOL WriteOnly = (MapType == D3D10_DDI_MAP_WRITE ||
                      MapType == D3D10_DDI_MAP_WRITE_DISCARD ||
                      MapType == D3D10_DDI_MAP_WRITE_NOOVERWRITE);
    BOOL IgnoreSync = (MapType == D3D10_DDI_MAP_WRITE_NOOVERWRITE);
    VOID *BasePtr = NULL;
    HRESULT Hr;

    if (Dev == NULL || Res == NULL || pMappedResource == NULL ||
        Subresource >= Res->SubresourceCount || (Res->BcTiled && Res->BcShadow == NULL) || Res->MsaaSamples)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Sub = &Res->Subresources[Subresource];

    if (Res->IsMapped && Res->MappedPtr != NULL)
    {
        Res->MapRefCount++;
        pMappedResource->pData = (Res->BcShadow ? Res->BcShadow : (BYTE *)Res->MappedPtr) + Sub->Offset;
        pMappedResource->RowPitch = Sub->RowPitch;
        pMappedResource->DepthPitch = Sub->SlicePitch;
        return;
    }

    if (MapType == D3D10_DDI_MAP_WRITE_DISCARD && Res->DynamicRingEnabled)
    {
        Hr = Ps4LockDiscardSlot(Dev, Res, DoNotWait, PS4_UMD_STAT_FLUSH_MAP, &BasePtr);
    }
    else
    {
        /*
         * Flush queued commands referencing this resource before CPU read or
         * destructive write so unsubmitted draws do not see overwritten data
         * and CPU reads see freshly rendered pixels. Another handle of a shared
         * resource can have queued commands too.
         */
        if (!IgnoreSync && Dev->CommandOffset > 0 &&
            (Res->LastQueuedBatch == Dev->CurrentBatch ||
             (!WriteOnly && (Res->IsShared || Res->IsOpened))))
        {
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_MAP, 1);
            if (FAILED(Ps4FlushCommandBuffer(Dev)))
                return;
        }
        Hr = Ps4LockAllocation(Dev, Res->hAllocation, ReadOnly, WriteOnly, DoNotWait, IgnoreSync, &BasePtr);
    }
    if (FAILED(Hr))
    {
        if (Ps4IsWasStillDrawing(Hr))
            Ps4SetError(Dev, PS4_DXGI_DDI_ERR_WASSTILLDRAWING);
        else
            Ps4SetError(Dev, Hr);
        return;
    }

    Res->IsMapped = TRUE;
    Res->MapRefCount = 1;
    Res->MappedSubresource = Subresource;
    Res->MappedAllocation = Res->hAllocation;
    Res->MappedPtr = BasePtr;

    pMappedResource->pData = (Res->BcShadow ? Res->BcShadow : (BYTE *)BasePtr) + Sub->Offset;
    pMappedResource->RowPitch = Sub->RowPitch;
    pMappedResource->DepthPitch = Sub->SlicePitch;
}

static VOID APIENTRY
Ps4ResourceUnmap(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hResource,
    UINT Subresource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;

    if (Dev == NULL || Res == NULL || !Res->IsMapped)
        return;

    if (Res->BcShadow != NULL && Res->MappedPtr != NULL && Subresource < Res->SubresourceCount)
    {
        const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[Subresource];
        UINT z;

        for (z = 0; z < Sub->Depth; ++z)
        {
            const UINT Offset = Sub->Offset + z * Sub->SlicePitch;
            Ps4UploadBcBlocks((BYTE *)Res->MappedPtr + Offset, Sub->RowPitch, 0, 0, Res->BcShadow + Offset,
                              Sub->RowPitch, Ps4Gfx7BcBlockCount(Sub->Width), Ps4Gfx7BcBlockCount(Sub->Height),
                              Res->BytesPerPixel);
        }
    }

    if (Res->MapRefCount > 1U)
    {
        Res->MapRefCount--;
        return;
    }

    if (Res->MappedAllocation != 0)
        Ps4UnlockAllocation(Dev, Res->MappedAllocation);

    Res->IsMapped = FALSE;
    Res->MapRefCount = 0;
    Res->MappedPtr = NULL;
    Res->MappedAllocation = 0;
}

static BOOL APIENTRY
Ps4ResourceIsStagingBusy(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;
    VOID *Ptr = NULL;
    HRESULT Hr;

    if (Dev == NULL || Res == NULL || Res->hAllocation == 0)
        return FALSE;

    if (Dev->CommandOffset > 0 && Res->LastQueuedBatch == Dev->CurrentBatch)
        return TRUE;

    Hr = Ps4LockAllocation(Dev, Res->hAllocation, TRUE, FALSE, TRUE, FALSE, &Ptr);
    if (SUCCEEDED(Hr))
    {
        Ps4UnlockAllocation(Dev, Res->hAllocation);
        return FALSE;
    }

    return Ps4IsWasStillDrawing(Hr);
}

static PS4_D3D11_QUERY *Ps4GetDrawPredicate(PS4_D3D11_DEVICE *Dev);
static BOOL Ps4PredicateAllows(PS4_D3D11_DEVICE *Dev, BOOL GpuCapable);
static HRESULT Ps4QueuePredicatedUpdate(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res,
                                       UINT Subresource, const D3D10_DDI_BOX *Box,
                                       const VOID *Data, UINT RowPitch, UINT DepthPitch);

static VOID Ps4EmitCopyRegionInternal(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Dst, UINT DstSubIdx,
                                      UINT DstX, UINT DstY, UINT DstZ, PS4_D3D11_RESOURCE *Src,
                                      UINT SrcSubIdx, const D3D10_DDI_BOX *pSrcBox, BOOL ForceConvert);

/*
 * Lock Bytes of memory that no command uses. The caller queues the copies from it, then sets
 * LastQueuedBatch. Never waits: NULL if the GPU still uses too much of the memory.
 */
static PS4_D3D11_UPLOAD *
Ps4LockUpload(PS4_D3D11_DEVICE *Dev, UINT Bytes, UINT *Offset, BYTE **Data)
{
    PS4_D3D11_UPLOAD *Chunk = &Dev->Uploads[Dev->UploadIndex];
    PS4_D3D11_UPLOAD *Spare = NULL;
    VOID *Base = NULL;
    UINT Size, i;

    if (Bytes == 0U || Bytes > PS4_D3D11_UPLOAD_MAX_BYTES)
        return NULL;
    Bytes = Ps4AlignUpU32(Bytes, PS4_D3D11_UPLOAD_ALIGN);

    /* The commands of the GPU use only what lies before Used. */
    if (Chunk->hAllocation != 0 && Bytes <= Chunk->Bytes - Chunk->Used)
    {
        if (FAILED(Ps4LockAllocation(Dev, Chunk->hAllocation, FALSE, TRUE, FALSE, TRUE, &Base)) || Base == NULL)
            return NULL;
        *Offset = Chunk->Used;
        *Data = (BYTE *)Base + Chunk->Used;
        Chunk->Used += Bytes;
        return Chunk;
    }

    /* The next chunk is the oldest one. */
    for (i = 1; i <= PS4_D3D11_UPLOAD_CHUNKS; ++i)
    {
        Chunk = &Dev->Uploads[(Dev->UploadIndex + i) % PS4_D3D11_UPLOAD_CHUNKS];
        if (Chunk->hAllocation != 0)
        {
            if (Chunk->LastQueuedBatch == Dev->CurrentBatch ||
                FAILED(Ps4LockAllocation(Dev, Chunk->hAllocation, FALSE, TRUE, TRUE, FALSE, &Base)))
                continue;
            if (Base != NULL && Bytes <= Chunk->Bytes)
                break;
            /* Idle, but too small. */
            Ps4UnlockAllocation(Dev, Chunk->hAllocation);
            Ps4DeallocateStandalone(Dev, Chunk->hAllocation);
            Dev->UploadBytes -= Chunk->Bytes;
            ZeroMemory(Chunk, sizeof(*Chunk));
        }
        if (Spare == NULL)
            Spare = Chunk;
    }
    if (i > PS4_D3D11_UPLOAD_CHUNKS)
    {
        Chunk = Spare;
        Size = max(Bytes, PS4_D3D11_UPLOAD_CHUNK_BYTES);
        if (Chunk == NULL || Size > PS4_D3D11_UPLOAD_MAX_BYTES - Dev->UploadBytes ||
            FAILED(Ps4AllocateStandaloneLinear(Dev, Size, &Chunk->hAllocation, NULL)))
            return NULL;
        Chunk->Bytes = Size;
        Dev->UploadBytes += Size;
        if (FAILED(Ps4LockAllocation(Dev, Chunk->hAllocation, FALSE, TRUE, FALSE, FALSE, &Base)) || Base == NULL)
            return NULL;
    }
    Dev->UploadIndex = (UINT)(Chunk - Dev->Uploads);
    Chunk->Used = Bytes;
    *Offset = 0;
    *Data = (BYTE *)Base;
    return Chunk;
}

/*
 * Let the GPU copy an update after the commands that still use the target, instead of waiting
 * for them. FALSE: nothing has happened, and the CPU must write the target.
 */
static BOOL
Ps4StageUpdate(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res, UINT Subresource, const D3D10_DDI_BOX *Box,
               const BYTE *Data, UINT RowPitch, UINT DepthPitch)
{
    const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[Subresource];
    const BOOL IsBuffer = Res->Dimension == D3D10DDIRESOURCE_BUFFER || Res->Dimension == D3D11DDIRESOURCE_BUFFEREX;
    const UINT Bpp = IsBuffer ? 1U : Res->BytesPerPixel;
    UINT Left = 0, Top = 0, Front = 0, Right = Sub->Width;
    UINT Bottom = IsBuffer ? 1U : Sub->Height, Back = IsBuffer ? 1U : Sub->Depth;
    UINT Columns, Rows, Slices, RowBytes, Copies, Offset, z, y;
    PS4_D3D11_SUBRESOURCE SourceSub;
    PS4_D3D11_RESOURCE Source;
    PS4_D3D11_UPLOAD *Chunk;
    BYTE *Upload;
    UINT64 Bytes;

    if (Box != NULL)
    {
        if (Box->left < 0 || Box->left >= Box->right ||
            (!IsBuffer && (Box->top < 0 || Box->front < 0 || Box->top >= Box->bottom || Box->front >= Box->back)))
            return FALSE;
        Left = (UINT)Box->left;
        Right = min(Right, (UINT)Box->right);
        if (!IsBuffer)
        {
            Top = (UINT)Box->top;
            Front = (UINT)Box->front;
            Bottom = min(Bottom, (UINT)Box->bottom);
            Back = min(Back, (UINT)Box->back);
        }
        if (Left >= Right || Top >= Bottom || Front >= Back)
            return FALSE;
    }
    Columns = Right - Left;
    Rows = Bottom - Top;
    Slices = Back - Front;

    ZeroMemory(&SourceSub, sizeof(SourceSub));
    SourceSub.Width = Columns;
    SourceSub.Height = Rows;
    SourceSub.Depth = Slices;
    if (Res->IsBlockCompressed)
    {
        /* Tiled blocks are one range for the GPU only if they are the whole slice. */
        if (!Res->BcTiled || Columns != Sub->Width || Rows != Sub->Height)
            return FALSE;
        Columns = Ps4Gfx7BcBlockCount(Columns);
        Rows = Ps4Gfx7BcBlockCount(Rows);
        SourceSub.RowPitch = Sub->RowPitch;
        SourceSub.SlicePitch = Sub->SlicePitch;
        RowBytes = Columns * Bpp;
        Copies = Slices;
    }
    else
    {
        /* The CP and SDMA copy whole DWORDs best, and 96-bit texels are no format of theirs. */
        if ((Bpp != 1U && Bpp != 2U && Bpp != 4U && Bpp != 8U && Bpp != 16U) ||
            (UINT64)Columns * Bpp > MAXUINT || ((Left * Bpp | Columns * Bpp | Sub->Offset) & 3U) != 0U ||
            (!IsBuffer && Res->Ps4Format == PS4_3D_FMT_UNKNOWN))
            return FALSE;
        RowBytes = Columns * Bpp;
        if ((UINT64)RowBytes * Rows > PS4_D3D11_UPLOAD_MAX_BYTES)
            return FALSE;
        SourceSub.RowPitch = RowBytes;
        SourceSub.SlicePitch = RowBytes * Rows;
        Copies = (Rows + 127U) / 128U * Slices;
    }
    Bytes = (UINT64)SourceSub.SlicePitch * Slices;

    if (Dev->StagedBatch != Dev->CurrentBatch)
    {
        Dev->StagedBatch = Dev->CurrentBatch;
        Dev->StagedCopies = 0;
    }
    if (Bytes > PS4_D3D11_UPLOAD_MAX_BYTES || Copies > PS4_D3D11_MAX_STAGED_COPIES - Dev->StagedCopies)
        return FALSE;
    Chunk = Ps4LockUpload(Dev, (UINT)Bytes, &Offset, &Upload);
    if (Chunk == NULL)
        return FALSE;

    if (RowPitch == 0U || IsBuffer)
        RowPitch = RowBytes;
    if (DepthPitch == 0U)
        DepthPitch = RowPitch * Rows;
    for (z = 0; z < Slices; ++z)
    {
        const BYTE *From = Data + (SIZE_T)z * DepthPitch;
        BYTE *To = Upload + (SIZE_T)z * SourceSub.SlicePitch;

        if (Res->IsBlockCompressed)
            Ps4UploadBcBlocks(To, SourceSub.RowPitch, 0, 0, From, RowPitch, Columns, Rows, Bpp);
        else
            for (y = 0; y < Rows; ++y)
                memcpy(To + (SIZE_T)y * RowBytes, From + (SIZE_T)y * RowPitch, RowBytes);
    }
    Ps4UnlockAllocation(Dev, Chunk->hAllocation);

    /* The memory as a resource of the same kind that is as large as the update. */
    ZeroMemory(&Source, sizeof(Source));
    SourceSub.Offset = Offset;
    Source.hAllocation = Chunk->hAllocation;
    Source.TotalAllocBytes = Chunk->Bytes;
    Source.Dimension = Res->Dimension;
    Source.DxgiFormat = Res->DxgiFormat;
    Source.Ps4Format = Res->Ps4Format;
    Source.BytesPerPixel = Res->BytesPerPixel;
    Source.IsBlockCompressed = Res->IsBlockCompressed;
    Source.BcTiled = Res->BcTiled;
    Source.SubresourceCount = 1U;
    Source.Subresources = &SourceSub;
    /* The batch counts the bytes of a chunk only once. */
    Source.LastQueuedBatch = Chunk->LastQueuedBatch;
    Dev->StagedCopies += Copies;
    Ps4EmitCopyRegionInternal(Dev, Res, Subresource, Left, Top, Front, &Source, 0, NULL, FALSE);
    Chunk->LastQueuedBatch = Dev->CurrentBatch;
    return TRUE;
}

static VOID APIENTRY
Ps4ResourceUpdateSubresourceUP(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    UINT DstSubresource,
    const D3D10_DDI_BOX *pDstBox,
    const VOID *pSysMemUP,
    UINT RowPitch,
    UINT DepthPitch)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate;
    const PS4_D3D11_SUBRESOURCE *Sub;
    VOID *BasePtr = NULL;
    BOOL IsBuffer;
    HRESULT Hr;

    if (Dev == NULL || Res == NULL || pSysMemUP == NULL ||
        DstSubresource >= Res->SubresourceCount)
    {
        return;
    }
    if (Res->DxgiFormat == DXGI_FORMAT_NV12)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (Res->MsaaSamples)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredicatedCopy && !Res->DepthTiled))
        return;
    Ps4DropHtile(Res);
    if (Dev->PredicationQuery != NULL)
    {
        Hr = Ps4QueuePredicatedUpdate(Dev, Res, DstSubresource, pDstBox, pSysMemUP, RowPitch, DepthPitch);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
        return;
    }

    Sub = &Res->Subresources[DstSubresource];
    IsBuffer = Res->Dimension == D3D10DDIRESOURCE_BUFFER || Res->Dimension == D3D11DDIRESOURCE_BUFFEREX;

    if (Res->DynamicRingEnabled && IsBuffer && !Res->IsMapped &&
        (pDstBox == NULL || (pDstBox->left == 0 && pDstBox->right >= (LONG)Sub->Width)))
    {
        /* The update replaces the whole buffer. */
        Hr = Ps4LockDiscardSlot(Dev, Res, FALSE, PS4_UMD_STAT_FLUSH_UPDATE, &BasePtr);
    }
    else
    {
        Hr = PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
        if (Dev->StageUpdates && Res->Usage == D3D10_DDI_USAGE_DEFAULT && Res->MapFlags == 0 && !Res->IsMapped &&
            !Res->IsShared && !Res->IsOpened && !Res->IsPrimary && !Res->DepthTiled && !Res->BcExpanded)
        {
            if (Dev->CommandOffset == 0 || Res->LastQueuedBatch != Dev->CurrentBatch)
                Hr = Ps4LockAllocation(Dev, Res->hAllocation, FALSE, TRUE, TRUE, FALSE, &BasePtr);
            if (Ps4IsWasStillDrawing(Hr) &&
                Ps4StageUpdate(Dev, Res, DstSubresource, pDstBox, (const BYTE *)pSysMemUP, RowPitch, DepthPitch))
                return;
        }
        if (Ps4IsWasStillDrawing(Hr))
        {
            /* Flush unsubmitted draws referencing this resource before CPU overwrite */
            if (FAILED(Ps4FlushIfResourceQueued(Dev, Res, PS4_UMD_STAT_FLUSH_UPDATE)))
                return;
            Hr = Ps4LockAllocation(Dev, Res->hAllocation, FALSE, TRUE, FALSE, FALSE, &BasePtr);
        }
    }
    if (FAILED(Hr) || BasePtr == NULL)
    {
        Ps4SetError(Dev, FAILED(Hr) ? Hr : E_FAIL);
        return;
    }

    if (IsBuffer)
    {
        UINT Left = 0;
        UINT Right = Sub->Width;
        if (pDstBox != NULL)
        {
            if (pDstBox->left >= pDstBox->right || pDstBox->left < 0)
            {
                Ps4UnlockAllocation(Dev, Res->hAllocation);
                return;
            }
            Left = (UINT)pDstBox->left;
            Right = (UINT)pDstBox->right;
            if (Right > Sub->Width)
                Right = Sub->Width;
        }
        if (Left < Right)
            memcpy((BYTE *)BasePtr + Sub->Offset + Left, pSysMemUP, Right - Left);
    }
    else
    {
        LONG Left = 0, Top = 0, Front = 0;
        LONG Right = (LONG)Sub->Width;
        LONG Bottom = (LONG)Sub->Height;
        LONG Back = (LONG)Sub->Depth;
        UINT CopyW, CopyH, CopyD;
        UINT CopyRowBytes;
        UINT SrcRowPitch;
        UINT SrcDepthPitch;
        UINT z, y;
        const BYTE *SrcBase = (const BYTE *)pSysMemUP;
        BYTE *DstBase = (BYTE *)BasePtr + Sub->Offset;

        if (pDstBox != NULL)
        {
            Left = pDstBox->left;
            Top = pDstBox->top;
            Front = pDstBox->front;
            Right = pDstBox->right;
            Bottom = pDstBox->bottom;
            Back = pDstBox->back;
            if (Left < 0) Left = 0;
            if (Top < 0) Top = 0;
            if (Front < 0) Front = 0;
            if (Right > (LONG)Sub->Width) Right = (LONG)Sub->Width;
            if (Bottom > (LONG)Sub->Height) Bottom = (LONG)Sub->Height;
            if (Back > (LONG)Sub->Depth) Back = (LONG)Sub->Depth;
        }

        if (Left >= Right || Top >= Bottom || Front >= Back)
        {
            Ps4UnlockAllocation(Dev, Res->hAllocation);
            return;
        }

        CopyW = (UINT)(Right - Left);
        CopyH = (UINT)(Bottom - Top);
        CopyD = (UINT)(Back - Front);

        if (Res->DepthTiled)
        {
            PS4_DEPTH_SLICE Dst, Src;

            Ps4GetDepthSlice(Res, Sub, BasePtr, &Dst);
            Ps4GetDepthSource(Res, pSysMemUP, RowPitch, CopyW, &Src);
            Ps4CopyDepthTexels(&Dst, (UINT)Left, (UINT)Top, &Src, 0, 0, CopyW, CopyH);
        }
        else if (Res->IsBlockCompressed)
        {
            UINT SubBlocksX = (Sub->Width + 3U) / 4U;
            UINT SubBlocksY = (Sub->Height + 3U) / 4U;
            UINT BlockLeft = (UINT)Left / 4U;
            UINT BlockTop = (UINT)Top / 4U;
            UINT CopyBlocksW = (CopyW + 3U) / 4U;
            UINT CopyBlocksH = (CopyH + 3U) / 4U;

            if (SubBlocksX == 0) SubBlocksX = 1;
            if (SubBlocksY == 0) SubBlocksY = 1;
            if (BlockLeft >= SubBlocksX || BlockTop >= SubBlocksY)
            {
                Ps4UnlockAllocation(Dev, Res->hAllocation);
                return;
            }
            if (CopyBlocksW > SubBlocksX - BlockLeft)
                CopyBlocksW = SubBlocksX - BlockLeft;
            if (CopyBlocksH > SubBlocksY - BlockTop)
                CopyBlocksH = SubBlocksY - BlockTop;

            CopyRowBytes = CopyBlocksW * Res->BytesPerPixel;
            SrcRowPitch = RowPitch ? RowPitch : CopyRowBytes;
            SrcDepthPitch = DepthPitch ? DepthPitch : (SrcRowPitch * CopyBlocksH);

            for (z = 0; z < CopyD; ++z)
            {
                const BYTE *SrcSlice = SrcBase + (SIZE_T)z * SrcDepthPitch;
                BYTE *DstSlice = DstBase + (SIZE_T)(Front + (LONG)z) * Sub->SlicePitch;
                if (Res->BcExpanded)
                    Ps4ExpandBc123Blocks(DstSlice, Sub->RowPitch, BlockLeft * 4U, BlockTop * 4U,
                                       Sub->Width, Sub->Height, SrcSlice, SrcRowPitch,
                                       CopyBlocksW, CopyBlocksH, Res->Ps4Format);
                else if (Res->BcTiled)
                    Ps4UploadBcBlocks(DstSlice, Sub->RowPitch, BlockLeft, BlockTop,
                                      SrcSlice, SrcRowPitch, CopyBlocksW, CopyBlocksH, Res->BytesPerPixel);
                else
                {
                    for (y = 0; y < CopyBlocksH; ++y)
                    {
                        BYTE *DstRow = DstSlice + (SIZE_T)(BlockTop + y) * Sub->RowPitch
                                                + (SIZE_T)BlockLeft * Res->BytesPerPixel;
                        memcpy(DstRow, SrcSlice + (SIZE_T)y * SrcRowPitch, CopyRowBytes);
                    }
                }
            }
        }
        else
        {
            CopyRowBytes = CopyW * Res->BytesPerPixel;
            SrcRowPitch = RowPitch ? RowPitch : CopyRowBytes;
            SrcDepthPitch = DepthPitch ? DepthPitch : (SrcRowPitch * CopyH);

            for (z = 0; z < CopyD; ++z)
            {
                const BYTE *SrcSlice = SrcBase + (SIZE_T)z * SrcDepthPitch;
                BYTE *DstSlice = DstBase + (SIZE_T)(Front + (LONG)z) * Sub->SlicePitch;
                for (y = 0; y < CopyH; ++y)
                {
                    BYTE *DstRow = DstSlice + (SIZE_T)(Top + (LONG)y) * Sub->RowPitch
                                            + (SIZE_T)Left * Res->BytesPerPixel;
                    memcpy(DstRow, SrcSlice + (SIZE_T)y * SrcRowPitch, CopyRowBytes);
                }
            }
        }
    }

    Ps4UnlockAllocation(Dev, Res->hAllocation);
}

static VOID Ps4PatchDrawPredicate(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY *Q,
                                  PS4_WDDM_3D_CMD *Cmd, UINT CmdOff);

/* The caller has asked Ps4PredicateAllows. */
static BOOL
Ps4QueueLinearCopy(
    PS4_D3D11_DEVICE *Dev,
    D3DKMT_HANDLE Src, UINT SrcOffset,
    D3DKMT_HANDLE Dst, UINT DstOffset,
    UINT ByteCount)
{
    PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedCopy ? Ps4GetDrawPredicate(Dev) : NULL;
    UINT Bindings = Predicate ? 3U : 2U;
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;

    if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
        return FALSE;

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_COPY_LINEAR);
    Cmd->CopyWidth = ByteCount;
    Cmd->CopyHeight = 1;
    Cmd->CopyBpp = 1;
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress), Src, SrcOffset, FALSE);
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress), Dst, DstOffset, TRUE);
    Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
    Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
    return TRUE;
}

static HRESULT
Ps4QueuePredicatedUpdate(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res,
                         UINT Subresource, const D3D10_DDI_BOX *Box,
                         const VOID *Data, UINT RowPitch, UINT DepthPitch)
{
    const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[Subresource];
    const BOOL IsBuffer = Res->Dimension == D3D10DDIRESOURCE_BUFFER ||
                          Res->Dimension == D3D11DDIRESOURCE_BUFFEREX;
    const UINT Bpp = IsBuffer ? 1U : Res->BytesPerPixel;
    const BOOL TiledBc = Res->BcTiled;
    UINT Left = 0, Top = 0, Front = 0, Width = Sub->Width, Height = Sub->Height, Depth = Sub->Depth;
    UINT RowBytes, SliceBytes, TotalBytes, z, y;
    UINT64 PackedBytes, SourceSlice;
    VOID *Upload = NULL;
    HRESULT Hr;

    if (!Res->hAllocation || !Bpp)
        return E_INVALIDARG;
    if (Res->DepthTiled)
        return E_NOTIMPL;
    if (Box)
    {
        if (Box->left >= Box->right || (!IsBuffer && (Box->top >= Box->bottom || Box->front >= Box->back)))
            return S_OK;
        if (Box->left < 0 || (UINT)Box->right > Width ||
            (!IsBuffer && (Box->top < 0 || Box->front < 0 ||
                            (UINT)Box->bottom > Height || (UINT)Box->back > Depth)))
            return E_INVALIDARG;
        Left = (UINT)Box->left;
        Width = (UINT)Box->right - Left;
        if (!IsBuffer)
        {
            Top = (UINT)Box->top;
            Front = (UINT)Box->front;
            Height = (UINT)Box->bottom - Top;
            Depth = (UINT)Box->back - Front;
        }
    }
    if (IsBuffer)
        Height = Depth = 1U;
    else if (Res->IsBlockCompressed)
    {
        if ((Left | Top) & 3U || ((Width & 3U) && Left + Width != Sub->Width) ||
            ((Height & 3U) && Top + Height != Sub->Height))
            return E_INVALIDARG;
        Left /= 4U;
        Top /= 4U;
        Width = Ps4Gfx7BcBlockCount(Width);
        Height = Ps4Gfx7BcBlockCount(Height);
    }
    PackedBytes = (UINT64)Width * Bpp;
    if (!PackedBytes || !Height || !Depth || PackedBytes > MAXUINT / Height)
        return E_INVALIDARG;
    RowBytes = (UINT)PackedBytes;
    SliceBytes = RowBytes * Height;
    if (SliceBytes > MAXUINT / Depth)
        return E_INVALIDARG;
    TotalBytes = SliceBytes * Depth;
    if (!RowPitch || IsBuffer)
        RowPitch = RowBytes;
    SourceSlice = DepthPitch ? DepthPitch : (UINT64)RowPitch * Height;
    if (RowPitch < RowBytes || (Depth > 1U && SourceSlice < (UINT64)(Height - 1U) * RowPitch + RowBytes) ||
        SourceSlice > MAXUINT || (UINT64)(Depth - 1U) * SourceSlice +
        (UINT64)(Height - 1U) * RowPitch + RowBytes > (SIZE_T)-1)
        return E_INVALIDARG;
    if (TiledBc)
    {
        ULONG Pitch, Span;
        /* A native mip chain pads the pitch and the rows further. */
        if (IsBuffer || !Res->IsBlockCompressed ||
            !Ps4Gfx7BcLayout(Sub->Width, Sub->Height, Bpp, &Pitch, &Span) ||
            Sub->RowPitch < Pitch || Sub->RowPitch % (8U * Bpp) != 0U ||
            Sub->SlicePitch < Span / Pitch * Sub->RowPitch ||
            (UINT64)Sub->Offset + (UINT64)(Front + Depth) * Sub->SlicePitch > Res->TotalAllocBytes)
            return E_INVALIDARG;
    }
    else if ((UINT64)Left * Bpp + RowBytes > Sub->RowPitch ||
             (UINT64)Sub->Offset + (UINT64)(Front + Depth - 1U) * Sub->SlicePitch +
             (UINT64)(Top + Height - 1U) * Sub->RowPitch + (UINT64)Left * Bpp + RowBytes > Res->TotalAllocBytes)
        return E_INVALIDARG;

    if (Dev->PredicateUpload && Dev->PredicateUploadBatch == Dev->CurrentBatch)
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_UPDATE, Dev->CommandOffset != 0);
        Hr = Ps4FlushCommandBuffer(Dev);
        if (FAILED(Hr))
            return Hr;
    }
    if (Dev->PredicateUploadBytes < TotalBytes)
    {
        D3DKMT_HANDLE NewUpload = 0;
        Hr = Ps4AllocateStandaloneLinear(Dev, TotalBytes, &NewUpload, NULL);
        if (FAILED(Hr))
            return Hr;
        Ps4DeallocateStandalone(Dev, Dev->PredicateUpload);
        Dev->PredicateUpload = NewUpload;
        Dev->PredicateUploadBytes = TotalBytes;
    }
    Hr = Ps4LockAllocation(Dev, Dev->PredicateUpload, FALSE, TRUE, FALSE, FALSE, &Upload);
    if (FAILED(Hr))
        return Hr;
    if (Upload)
        for (z = 0; z < Depth; ++z)
            for (y = 0; y < Height; ++y)
                memcpy((BYTE *)Upload + (SIZE_T)z * SliceBytes + (SIZE_T)y * RowBytes,
                       (const BYTE *)Data + (SIZE_T)z * (SIZE_T)SourceSlice + (SIZE_T)y * RowPitch, RowBytes);
    Ps4UnlockAllocation(Dev, Dev->PredicateUpload);
    if (!Upload)
        return E_FAIL;

    if (TiledBc)
    {
        /* Each pass takes one row of blocks. */
        for (y = 0; y < Depth * Height; ++y)
        {
            const UINT Row = Top + y % Height;
            UINT x = 0;
            z = y / Height;
            while (x < Width)
            {
                UINT Target = (Front + z) * Sub->SlicePitch +
                              Ps4Gfx7BcBlockOffset(Left + x, Row, Sub->RowPitch, Bpp);
                UINT Run = ((Left + x) & 1U) == 0 && Width - x >= 2U ? 2U : 1U;
                if (!Ps4QueueLinearCopy(Dev, Dev->PredicateUpload, y * RowBytes + x * Bpp,
                                        Res->hAllocation, Sub->Offset + Target, Run * Bpp))
                    return E_FAIL;
                Dev->PredicateUploadBatch = Dev->CurrentBatch;
                Ps4MarkResourceQueued(Dev, Res);
                x += Run;
            }
        }
        return S_OK;
    }
    for (z = 0; z < Depth; ++z)
        for (y = 0; y < Height; ++y)
        {
            UINT Target = Sub->Offset + (Front + z) * Sub->SlicePitch + (Top + y) * Sub->RowPitch + Left * Bpp;
            if (!Ps4QueueLinearCopy(Dev, Dev->PredicateUpload, z * SliceBytes + y * RowBytes,
                                    Res->hAllocation, Target, RowBytes))
                return E_FAIL;
            Dev->PredicateUploadBatch = Dev->CurrentBatch;
            Ps4MarkResourceQueued(Dev, Res);
        }
    return S_OK;
}

static VOID
Ps4EmitBcTiledCopy(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Dst,
                const PS4_D3D11_SUBRESOURCE *DstSub, UINT DstX, UINT DstY, UINT DstZ,
                PS4_D3D11_RESOURCE *Src, const PS4_D3D11_SUBRESOURCE *SrcSub,
                UINT SrcX, UINT SrcY, UINT SrcZ, UINT Width, UINT Height)
{
    const UINT SrcBase = SrcSub->Offset + SrcZ * SrcSub->SlicePitch;
    const UINT DstBase = DstSub->Offset + DstZ * DstSub->SlicePitch;
    PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedCopy ? Ps4GetDrawPredicate(Dev) : NULL;
    UINT Bindings = Predicate ? 3U : 2U;
    UINT X, Y;
    UINT BlockBytes = Src->BytesPerPixel;

    if (Src->hAllocation == Dst->hAllocation && SrcBase == DstBase)
    {
        if (SrcX != DstX || SrcY != DstY)
            Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    if (Src->BcTiled && Dst->BcTiled && SrcX == 0U && SrcY == 0U && DstX == 0U && DstY == 0U &&
        SrcSub->Width == DstSub->Width && SrcSub->Height == DstSub->Height &&
        SrcSub->RowPitch == DstSub->RowPitch && SrcSub->SlicePitch == DstSub->SlicePitch &&
        Width == Ps4Gfx7BcBlockCount(SrcSub->Width) && Height == Ps4Gfx7BcBlockCount(SrcSub->Height))
    {
        if (!Ps4QueueLinearCopy(Dev, Src->hAllocation, SrcBase,
                                Dst->hAllocation, DstBase, SrcSub->SlicePitch))
        {
            Ps4SetError(Dev, E_FAIL);
            return;
        }
        Ps4MarkResourceQueued(Dev, Src);
        Ps4MarkResourceQueued(Dev, Dst);
        return;
    }

    /* An SDMA rectangle walks tile columns; only an even/odd X pair is contiguous in Morton order. */
    for (Y = 0; Y < Height; ++Y)
    {
        for (X = 0; X < Width && X < 8U;)
        {
            ULONG SrcColumn, DstColumn, SrcStride, DstStride;
            ULONG SrcOff = SrcBase + Ps4Gfx7BcColumnBase(SrcX + X, SrcY + Y,
                SrcSub->RowPitch, BlockBytes, Src->BcTiled, &SrcColumn, &SrcStride);
            ULONG DstOff = DstBase + Ps4Gfx7BcColumnBase(DstX + X, DstY + Y,
                DstSub->RowPitch, BlockBytes, Dst->BcTiled, &DstColumn, &DstStride);
            UINT Run = 1U;
            UINT Columns;
            UINT CmdOff;
            PS4_WDDM_3D_CMD *Cmd;
            UINT CopiedColumns = 0U;

            if (X + 1U < Width && X + 1U < 8U &&
                ((SrcX + X) & 1U) == 0U && ((DstX + X) & 1U) == 0U &&
                ((Width - X - 1U) & 7U) != 0U)
                Run = 2U;
            Columns = (Width - X - Run) / 8U + 1U;

            while (CopiedColumns < Columns)
            {
                UINT ColumnRows = min(128U, Columns - CopiedColumns);
                ULONG ChunkSrcOff = SrcOff + CopiedColumns * SrcStride;
                ULONG ChunkDstOff = DstOff + CopiedColumns * DstStride;

                if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd), Bindings, Bindings))
                {
                    Ps4SetError(Dev, E_FAIL);
                    return;
                }

                CmdOff = Dev->CommandOffset;
                Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
                Ps4InitCmdHeader(Cmd, PS4_3D_OP_COPY_2D);
                Cmd->SrcPitchBytes = SrcStride;
                Cmd->DstPitchBytes = DstStride;
                Cmd->SrcX = SrcColumn;
                Cmd->DstX = DstColumn;
                Cmd->CopyWidth = Run;
                Cmd->CopyHeight = ColumnRows;
                Cmd->CopyBpp = BlockBytes;
                Cmd->CopyFormat = (ULONG)Src->Ps4Format;
                Cmd->RtvFormat = (ULONG)Dst->Ps4Format;
                /* The miniport copies equal formats with the CP and checks these extents. */
                Cmd->SrcWidth = SrcColumn + Run;
                Cmd->DstWidth = DstColumn + Run;
                Cmd->SrcHeight = Cmd->DstHeight = ColumnRows;
                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
                                Src->hAllocation, ChunkSrcOff, FALSE);
                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                                Dst->hAllocation, ChunkDstOff, TRUE);
                Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
                Dev->CommandOffset += sizeof(*Cmd);
                Ps4MarkResourceQueued(Dev, Src);
                Ps4MarkResourceQueued(Dev, Dst);
                CopiedColumns += ColumnRows;
            }
            X += Run;
        }
    }
}

/* Copies part of a slice when at least one side has the depth tiling. */
static HRESULT
Ps4CopyDepthSlice(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_RESOURCE *Dst,
    const PS4_D3D11_SUBRESOURCE *DstSub,
    UINT DstX,
    UINT DstY,
    PS4_D3D11_RESOURCE *Src,
    const PS4_D3D11_SUBRESOURCE *SrcSub,
    const D3D10_DDI_BOX *Box)
{
    const BOOL SameAllocation = Src->hAllocation == Dst->hAllocation;
    const BOOL HasStencil = Ps4HasSeparateStencilPlane(Src->DxgiFormat, Src->Ps4Format);
    UINT Left = 0, Top = 0, Right = SrcSub->Width, Bottom = SrcSub->Height;
    PS4_DEPTH_SLICE To, From;
    VOID *SrcData, *DstData;
    HRESULT Hr;

    if (Src->IsMapped || Dst->IsMapped || HasStencil != Ps4HasSeparateStencilPlane(Dst->DxgiFormat, Dst->Ps4Format) ||
        (HasStencil ? Src->Ps4Format != Dst->Ps4Format : Src->BytesPerPixel != Dst->BytesPerPixel) ||
        (SameAllocation && SrcSub->Offset == DstSub->Offset))
        return E_INVALIDARG;
    if (Box != NULL)
    {
        if (Box->left >= Box->right || Box->top >= Box->bottom || Box->front > 0 || Box->back < 1)
            return S_OK;
        Left = Box->left > 0 ? (UINT)Box->left : 0U;
        Top = Box->top > 0 ? (UINT)Box->top : 0U;
        Right = Box->right > 0 ? min(Right, (UINT)Box->right) : 0U;
        Bottom = Box->bottom > 0 ? min(Bottom, (UINT)Box->bottom) : 0U;
    }
    if (Left >= Right || Top >= Bottom || DstX >= DstSub->Width || DstY >= DstSub->Height)
        return S_OK;
    Right = min(Right, Left + (DstSub->Width - DstX));
    Bottom = min(Bottom, Top + (DstSub->Height - DstY));
    Ps4DropHtile(Dst);

    if (Src->DepthTiled && Dst->DepthTiled && SrcSub->Width == DstSub->Width && SrcSub->Height == DstSub->Height &&
        SrcSub->RowPitch == DstSub->RowPitch && Left == 0U && Top == 0U && DstX == 0U && DstY == 0U &&
        Right == SrcSub->Width && Bottom == SrcSub->Height)
    {
        const UINT Bytes = SrcSub->RowPitch * Ps4AlignUpU32(SrcSub->Height, 8U);

        if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredicatedCopy))
            return S_OK;
        Ps4GetDepthSlice(Src, SrcSub, NULL, &From);
        Ps4GetDepthSlice(Dst, DstSub, NULL, &To);
        if (!Ps4QueueLinearCopy(Dev, Src->hAllocation, SrcSub->Offset, Dst->hAllocation, DstSub->Offset, Bytes) ||
            (HasStencil &&
             !Ps4QueueLinearCopy(Dev, Src->hAllocation, (UINT)(ULONG_PTR)From.Stencil,
                                 Dst->hAllocation, (UINT)(ULONG_PTR)To.Stencil, Bytes / Src->BytesPerPixel)))
            return E_FAIL;
        Ps4MarkResourceQueued(Dev, Src);
        Ps4MarkResourceQueued(Dev, Dst);
        return S_OK;
    }

    /* No engine that the driver uses can convert the tiling or the format. */
    if (!Ps4PredicateAllows(Dev, FALSE))
        return S_OK;
    Hr = Ps4FlushIfResourceQueued(Dev, Src, PS4_UMD_STAT_FLUSH_CPU);
    if (SUCCEEDED(Hr))
        Hr = Ps4FlushIfResourceQueued(Dev, Dst, PS4_UMD_STAT_FLUSH_CPU);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4LockAllocation(Dev, Src->hAllocation, !SameAllocation, FALSE, FALSE, FALSE, &SrcData);
    if (FAILED(Hr))
        return Hr;
    DstData = SrcData;
    if (!SameAllocation)
        Hr = Ps4LockAllocation(Dev, Dst->hAllocation, FALSE, FALSE, FALSE, FALSE, &DstData);
    if (SUCCEEDED(Hr))
    {
        if (SrcData && DstData)
        {
            Ps4GetDepthSlice(Src, SrcSub, SrcData, &From);
            Ps4GetDepthSlice(Dst, DstSub, DstData, &To);
            Ps4CopyDepthTexels(&To, DstX, DstY, &From, Left, Top, Right - Left, Bottom - Top);
        }
        else
            Hr = E_FAIL;
        if (!SameAllocation)
            Ps4UnlockAllocation(Dev, Dst->hAllocation);
    }
    Ps4UnlockAllocation(Dev, Src->hAllocation);
    return Hr;
}

static HRESULT
Ps4CopyNv12Slice(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_RESOURCE *Dst,
    const PS4_D3D11_SUBRESOURCE *DstSub,
    PS4_D3D11_RESOURCE *Src,
    const PS4_D3D11_SUBRESOURCE *SrcSub)
{
    BOOL SameAllocation = Src->hAllocation == Dst->hAllocation;
    VOID *SrcData, *DstData;
    HRESULT Hr;

    if (Src->IsMapped || Dst->IsMapped)
        return E_INVALIDARG;

    /* Decode output is CPU-backed. Do not make the entire decoder pool
     * GPU-resident just to transfer one slice. */
    Hr = Ps4FlushIfResourceQueued(Dev, Src, PS4_UMD_STAT_FLUSH_CPU);
    if (SUCCEEDED(Hr))
        Hr = Ps4FlushIfResourceQueued(Dev, Dst, PS4_UMD_STAT_FLUSH_CPU);
    if (FAILED(Hr))
        return Hr;

    Hr = Ps4LockAllocation(Dev, Src->hAllocation, !SameAllocation, FALSE, FALSE, FALSE, &SrcData);
    if (FAILED(Hr))
        return Hr;

    DstData = SrcData;
    if (!SameAllocation)
        Hr = Ps4LockAllocation(Dev, Dst->hAllocation, FALSE, TRUE, FALSE, FALSE, &DstData);
    if (SUCCEEDED(Hr))
    {
        if (SrcData && DstData)
            memcpy((BYTE *)DstData + DstSub->Offset, (const BYTE *)SrcData + SrcSub->Offset, SrcSub->SlicePitch);
        else
            Hr = E_FAIL;
        if (!SameAllocation)
            Ps4UnlockAllocation(Dev, Dst->hAllocation);
    }
    Ps4UnlockAllocation(Dev, Src->hAllocation);
    return Hr;
}

static VOID
Ps4EmitCopyRegionInternal(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_RESOURCE *Dst,
    UINT DstSubIdx,
    UINT DstX,
    UINT DstY,
    UINT DstZ,
    PS4_D3D11_RESOURCE *Src,
    UINT SrcSubIdx,
    const D3D10_DDI_BOX *pSrcBox,
    BOOL ForceConvert)
{
    const PS4_D3D11_SUBRESOURCE *DstSub;
    const PS4_D3D11_SUBRESOURCE *SrcSub;
    BOOL IsBuffer;

    if (Dev == NULL || Dst == NULL || Src == NULL ||
        DstSubIdx >= Dst->SubresourceCount || SrcSubIdx >= Src->SubresourceCount ||
        Dst->hAllocation == 0 || Src->hAllocation == 0)
    {
        return;
    }

    DstSub = &Dst->Subresources[DstSubIdx];
    SrcSub = &Src->Subresources[SrcSubIdx];
    if (Src->MsaaSamples || Dst->MsaaSamples)
    {
        PS4_D3D11_QUERY *Predicate;
        UINT Bindings;
        UINT CmdOff;
        PS4_WDDM_3D_CMD *Cmd;
        if (!Ps4WddmIsMsaaColorFormat(Src->Ps4Format) &&
            !(Dev->HasExperimentalMsaaDepthCopy && Ps4WddmIsMsaaDepthFormat(Src->Ps4Format)))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        if (!Ps4MsaaCopyCompatible(Dst, Src) || ForceConvert || pSrcBox != NULL ||
            DstX || DstY || DstZ || SrcSub->Width != DstSub->Width || SrcSub->Height != DstSub->Height ||
            Src->hAllocation == Dst->hAllocation)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication))
            return;
        Predicate = Ps4GetDrawPredicate(Dev);
        Bindings = Predicate ? 3U : 2U;
        if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd), Bindings, Bindings))
            return;
        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_COPY_MSAA_RGBA8);
        Cmd->SrcWidth = Cmd->DstWidth = SrcSub->Width;
        Cmd->SrcHeight = Cmd->DstHeight = SrcSub->Height;
        Cmd->SrcPitchBytes = SrcSub->RowPitch;
        Cmd->DstPitchBytes = DstSub->RowPitch;
        Cmd->CopyFormat = Src->Ps4Format;
        Cmd->CopyBpp = Src->MsaaSamples;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress), Src->hAllocation, SrcSub->Offset, FALSE);
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress), Dst->hAllocation, DstSub->Offset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
        Dev->CommandOffset += sizeof(*Cmd);
        Ps4MarkResourceQueued(Dev, Src);
        Ps4MarkResourceQueued(Dev, Dst);
        return;
    }
    if (Src->DepthTiled || Dst->DepthTiled)
    {
        HRESULT Hr = DstZ != 0U ? E_INVALIDARG :
                                  Ps4CopyDepthSlice(Dev, Dst, DstSub, DstX, DstY, Src, SrcSub, pSrcBox);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
        return;
    }
    if (Src->DxgiFormat == DXGI_FORMAT_NV12 || Dst->DxgiFormat == DXGI_FORMAT_NV12)
    {
        HRESULT Hr;
        if (ForceConvert || Src->Ps4Format != Dst->Ps4Format ||
            ((Src->DxgiFormat == DXGI_FORMAT_NV12) != (Dst->DxgiFormat == DXGI_FORMAT_NV12)) ||
            DstX != 0U || DstY != 0U || DstZ != 0U ||
            SrcSub->Width != DstSub->Width || SrcSub->Height != DstSub->Height ||
            SrcSub->RowPitch != DstSub->RowPitch || SrcSub->SlicePitch != DstSub->SlicePitch ||
            (pSrcBox != NULL &&
             (pSrcBox->left != 0 || pSrcBox->top != 0 || pSrcBox->front != 0 ||
              pSrcBox->right != (LONG)SrcSub->Width || pSrcBox->bottom != (LONG)SrcSub->Height ||
              pSrcBox->back != 1)) ||
            (Src->hAllocation == Dst->hAllocation && SrcSub->Offset == DstSub->Offset))
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (!Ps4PredicateAllows(Dev, FALSE))
            return;
        Hr = Ps4CopyNv12Slice(Dev, Dst, DstSub, Src, SrcSub);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
        return;
    }

    IsBuffer = (Dst->Dimension == D3D10DDIRESOURCE_BUFFER ||
                Dst->Dimension == D3D11DDIRESOURCE_BUFFEREX ||
                Src->Dimension == D3D10DDIRESOURCE_BUFFER ||
                Src->Dimension == D3D11DDIRESOURCE_BUFFEREX);

    if (IsBuffer)
    {
        UINT SrcOffset = 0;
        UINT CopyBytes = SrcSub->Width;

        if (pSrcBox != NULL)
        {
            if (pSrcBox->left < 0 || pSrcBox->left >= pSrcBox->right)
                return;
            SrcOffset = (UINT)pSrcBox->left;
            CopyBytes = (UINT)(pSrcBox->right - pSrcBox->left);
        }
        if (SrcOffset >= SrcSub->Width || DstX >= DstSub->Width)
            return;
        if (CopyBytes > SrcSub->Width - SrcOffset)
            CopyBytes = SrcSub->Width - SrcOffset;
        if (CopyBytes > DstSub->Width - DstX)
            CopyBytes = DstSub->Width - DstX;
        if (CopyBytes == 0)
            return;

        if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredicatedCopy))
            return;
        if (!Ps4QueueLinearCopy(Dev, Src->hAllocation, SrcSub->Offset + SrcOffset,
                                Dst->hAllocation, DstSub->Offset + DstX, CopyBytes))
            return;

        Ps4MarkResourceQueued(Dev, Src);
        Ps4MarkResourceQueued(Dev, Dst);
        return;
    }

    /* Texture 1D / 2D / 3D / Cube copy */
    {
        LONG SrcLeft = 0, SrcTop = 0, SrcFront = 0;
        LONG SrcRight = (LONG)SrcSub->Width;
        LONG SrcBottom = (LONG)SrcSub->Height;
        LONG SrcBack = (LONG)SrcSub->Depth;
        UINT CopyD, z, CmdSrcW, CmdSrcH, CmdDstW, CmdDstH, CmdCopyW, CmdCopyH;
        LONG CmdSrcX, CmdSrcY, CmdDstX, CmdDstY;
        BOOL SrcBc = Src->IsBlockCompressed;
        BOOL DstBc = Dst->IsBlockCompressed;
        BOOL IsBc = SrcBc || DstBc;
        BOOL SameCopyFmt = (Src->Ps4Format == Dst->Ps4Format &&
                            Src->BytesPerPixel == Dst->BytesPerPixel);
        BOOL NeedConvert = (!IsBc) &&
                           ((ForceConvert && !SameCopyFmt) ||
                            (Src->BytesPerPixel != Dst->BytesPerPixel));
        BOOL DstPitchAligned = (!IsBc) &&
                               Ps4IsPitchAlignedForCb(DstSub->RowPitch, Dst->BytesPerPixel);

        if (NeedConvert && !DstPitchAligned)
        {
            if (SameCopyFmt ||
                (Src->Ps4Format == PS4_3D_FMT_B8G8R8A8_UNORM &&
                 Dst->Ps4Format == PS4_3D_FMT_B8G8R8X8_UNORM &&
                 Src->BytesPerPixel == 4U && Dst->BytesPerPixel == 4U))
            {
                NeedConvert = FALSE;
            }
            else
            {
                return;
            }
        }

        if (pSrcBox != NULL)
        {
            SrcLeft = pSrcBox->left;
            SrcTop = pSrcBox->top;
            SrcFront = pSrcBox->front;
            SrcRight = pSrcBox->right;
            SrcBottom = pSrcBox->bottom;
            SrcBack = pSrcBox->back;
            if (SrcLeft < 0) SrcLeft = 0;
            if (SrcTop < 0) SrcTop = 0;
            if (SrcFront < 0) SrcFront = 0;
            if (SrcRight > (LONG)SrcSub->Width) SrcRight = (LONG)SrcSub->Width;
            if (SrcBottom > (LONG)SrcSub->Height) SrcBottom = (LONG)SrcSub->Height;
            if (SrcBack > (LONG)SrcSub->Depth) SrcBack = (LONG)SrcSub->Depth;
        }

        if (SrcLeft >= SrcRight || SrcTop >= SrcBottom || SrcFront >= SrcBack)
            return;

        CopyD = (UINT)(SrcBack - SrcFront);
        if (DstZ >= DstSub->Depth)
            return;
        if (CopyD > DstSub->Depth - DstZ) CopyD = DstSub->Depth - DstZ;

        /*
         * A compressed block aliases one uncompressed 64- or 128-bit texel.
         * Normalize each side separately before comparing or clipping extents.
         */
        if (IsBc && (Src->BytesPerPixel != Dst->BytesPerPixel ||
            (SrcBc && (((SrcLeft | SrcTop) & 3) != 0 ||
             ((SrcRight & 3) != 0 && SrcRight != (LONG)SrcSub->Width) ||
             ((SrcBottom & 3) != 0 && SrcBottom != (LONG)SrcSub->Height))) ||
            (DstBc && ((DstX | DstY) & 3U) != 0U)))
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        CmdSrcW = SrcBc ? Ps4Gfx7BcBlockCount(SrcSub->Width) : SrcSub->Width;
        CmdSrcH = SrcBc ? Ps4Gfx7BcBlockCount(SrcSub->Height) : SrcSub->Height;
        CmdDstW = DstBc ? Ps4Gfx7BcBlockCount(DstSub->Width) : DstSub->Width;
        CmdDstH = DstBc ? Ps4Gfx7BcBlockCount(DstSub->Height) : DstSub->Height;
        CmdSrcX = SrcBc ? SrcLeft / 4 : SrcLeft;
        CmdSrcY = SrcBc ? SrcTop / 4 : SrcTop;
        CmdDstX = DstBc ? (LONG)(DstX / 4U) : (LONG)DstX;
        CmdDstY = DstBc ? (LONG)(DstY / 4U) : (LONG)DstY;
        CmdCopyW = (SrcBc ? Ps4Gfx7BcBlockCount(SrcRight) : (UINT)SrcRight) - (UINT)CmdSrcX;
        CmdCopyH = (SrcBc ? Ps4Gfx7BcBlockCount(SrcBottom) : (UINT)SrcBottom) - (UINT)CmdSrcY;

        if ((UINT)CmdDstX >= CmdDstW || (UINT)CmdDstY >= CmdDstH)
            return;
        if (CmdCopyW > CmdDstW - (UINT)CmdDstX) CmdCopyW = CmdDstW - (UINT)CmdDstX;
        if (CmdCopyH > CmdDstH - (UINT)CmdDstY) CmdCopyH = CmdDstH - (UINT)CmdDstY;

        if (!Ps4PredicateAllows(Dev, NeedConvert ? Dev->HasExperimentalPredication : Dev->HasGpuPredicatedCopy))
            return;
        if (Src->BcTiled || Dst->BcTiled)
        {
            for (z = 0; z < CopyD; ++z)
                Ps4EmitBcTiledCopy(Dev, Dst, DstSub, CmdDstX, CmdDstY, DstZ + z,
                                   Src, SrcSub, CmdSrcX, CmdSrcY, (UINT)SrcFront + z, CmdCopyW, CmdCopyH);
            return;
        }

        for (z = 0; z < CopyD; ++z)
        {
            PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedCopy ? Ps4GetDrawPredicate(Dev) : NULL;
            UINT Bindings = Predicate ? 3U : 2U;
            UINT SrcOff = SrcSub->Offset + (UINT)(SrcFront + (LONG)z) * SrcSub->SlicePitch;
            UINT DstOff = DstSub->Offset + (DstZ + z) * DstSub->SlicePitch;
            UINT CopiedRows = 0;

            if (SrcOff >= Src->TotalAllocBytes || DstOff >= Dst->TotalAllocBytes)
                break;

            while (CopiedRows < CmdCopyH)
            {
                const UINT Rows = min(128U, CmdCopyH - CopiedRows);
                UINT CmdOff;
                PS4_WDDM_3D_CMD *Cmd;

                if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
                    return;

                CmdOff = Dev->CommandOffset;
                Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
                Ps4InitCmdHeader(Cmd, NeedConvert ? PS4_3D_OP_BLT_CONVERT : PS4_3D_OP_COPY_2D);

                Cmd->CopyFormat = (ULONG)Src->Ps4Format;
                Cmd->RtvFormat = (ULONG)Dst->Ps4Format;
                Cmd->SrcPitchBytes = SrcSub->RowPitch;
                Cmd->DstPitchBytes = DstSub->RowPitch;
                Cmd->SrcWidth = CmdSrcW;
                Cmd->SrcHeight = CmdSrcH;
                Cmd->DstWidth = CmdDstW;
                Cmd->DstHeight = CmdDstH;
                Cmd->SrcX = CmdSrcX;
                Cmd->SrcY = CmdSrcY + (LONG)CopiedRows;
                Cmd->SrcRight = CmdSrcX + (LONG)CmdCopyW;
                Cmd->SrcBottom = Cmd->SrcY + (LONG)Rows;
                Cmd->DstX = CmdDstX;
                Cmd->DstY = CmdDstY + (LONG)CopiedRows;
                Cmd->DstRight = CmdDstX + (LONG)CmdCopyW;
                Cmd->DstBottom = Cmd->DstY + (LONG)Rows;
                Cmd->CopyWidth = CmdCopyW;
                Cmd->CopyHeight = Rows;
                Cmd->CopyBpp = Dst->BytesPerPixel;
                Cmd->BltLinearFilter = 0;
                if (Rows != CmdCopyH)
                {
                    Cmd->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
                    Cmd->ScissorLeft = Cmd->DstX;
                    Cmd->ScissorTop = Cmd->DstY;
                    Cmd->ScissorRight = Cmd->DstRight;
                    Cmd->ScissorBottom = Cmd->DstBottom;
                }

                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
                                Src->hAllocation, SrcOff, FALSE);
                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                                Dst->hAllocation, DstOff, TRUE);
                Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);

                Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
                Ps4MarkResourceQueued(Dev, Src);
                Ps4MarkResourceQueued(Dev, Dst);
                CopiedRows += Rows;
            }
        }
    }
}

static VOID APIENTRY
Ps4ResourceCopyRegion(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    UINT DstSubresource,
    UINT DstX,
    UINT DstY,
    UINT DstZ,
    D3D10DDI_HRESOURCE hSrcResource,
    UINT SrcSubresource,
    const D3D10_DDI_BOX *pSrcBox)
{
    Ps4EmitCopyRegionInternal(
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
        (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate,
        DstSubresource, DstX, DstY, DstZ,
        (PS4_D3D11_RESOURCE *)hSrcResource.pDrvPrivate,
        SrcSubresource, pSrcBox, FALSE);
}

static VOID APIENTRY
Ps4ResourceCopy(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    D3D10DDI_HRESOURCE hSrcResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Dst = (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate;
    PS4_D3D11_RESOURCE *Src = (PS4_D3D11_RESOURCE *)hSrcResource.pDrvPrivate;
    UINT Count, i;

    if (Dev == NULL || Dst == NULL || Src == NULL)
        return;

    Count = (Dst->SubresourceCount < Src->SubresourceCount)
        ? Dst->SubresourceCount : Src->SubresourceCount;
    for (i = 0; i < Count; ++i)
        Ps4EmitCopyRegionInternal(Dev, Dst, i, 0, 0, 0, Src, i, NULL, FALSE);
}

static VOID APIENTRY
Ps4ResourceConvertRegion(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    UINT DstSubresource,
    UINT DstX,
    UINT DstY,
    UINT DstZ,
    D3D10DDI_HRESOURCE hSrcResource,
    UINT SrcSubresource,
    const D3D10_DDI_BOX *pSrcBox)
{
    Ps4EmitCopyRegionInternal(
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
        (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate,
        DstSubresource, DstX, DstY, DstZ,
        (PS4_D3D11_RESOURCE *)hSrcResource.pDrvPrivate,
        SrcSubresource, pSrcBox, TRUE);
}

static VOID APIENTRY
Ps4ResourceConvert(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    D3D10DDI_HRESOURCE hSrcResource)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Dst = (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate;
    PS4_D3D11_RESOURCE *Src = (PS4_D3D11_RESOURCE *)hSrcResource.pDrvPrivate;
    UINT Count, i;

    if (Dev == NULL || Dst == NULL || Src == NULL)
        return;

    Count = (Dst->SubresourceCount < Src->SubresourceCount)
        ? Dst->SubresourceCount : Src->SubresourceCount;
    for (i = 0; i < Count; ++i)
        Ps4EmitCopyRegionInternal(Dev, Dst, i, 0, 0, 0, Src, i, NULL, TRUE);
}

static VOID APIENTRY
Ps4ResourceResolveSubresource(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstResource,
    UINT DstSubresource,
    D3D10DDI_HRESOURCE hSrcResource,
    UINT SrcSubresource,
    DXGI_FORMAT ResolveFormat)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Dst = (PS4_D3D11_RESOURCE *)hDstResource.pDrvPrivate;
    PS4_D3D11_RESOURCE *Src = (PS4_D3D11_RESOURCE *)hSrcResource.pDrvPrivate;
    BOOL NeedConvert = FALSE;

    if (Src != NULL && Dst != NULL && (Src->MsaaSamples || Dst->MsaaSamples))
    {
        PS4_WDDM_3D_CMD *Cmd;
        PS4_D3D11_QUERY *Predicate;
        const PS4_D3D11_SUBRESOURCE *S, *D;
        UINT CmdOff, Bindings;
        if (Dev == NULL)
            return;
        /* D3D11 resolves no depth; shaders load its samples. */
        if (!Src->MsaaSamples || Dst->MsaaSamples ||
            ((Src->BindFlags | Dst->BindFlags) & D3D10_DDI_BIND_DEPTH_STENCIL) ||
            !Ps4MsaaColorFormatSupported(Dev, ResolveFormat) ||
            !Ps4WddmMsaaResolveBpp(Ps4DxgiToPs4Format(ResolveFormat)) ||
            !Ps4MsaaColorViewSupported(Dev, Src->DxgiFormat, ResolveFormat) ||
            !Ps4MsaaColorViewSupported(Dev, Dst->DxgiFormat, ResolveFormat) ||
            Dst->Dimension != D3D10DDIRESOURCE_TEXTURE2D || Dst->Usage != D3D10_DDI_USAGE_DEFAULT ||
            DstSubresource >= Dst->SubresourceCount || SrcSubresource >= Src->SubresourceCount ||
            !Dst->hAllocation || !Src->hAllocation || Dst->hAllocation == Src->hAllocation)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        S = &Src->Subresources[SrcSubresource];
        D = &Dst->Subresources[DstSubresource];
        if (S->Width != D->Width || S->Height != D->Height)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredicatedMsaaResolve))
            return;
        Predicate = Ps4GetDrawPredicate(Dev);
        Bindings = Predicate ? 3U : 2U;
        if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd), Bindings, Bindings))
            return;
        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_RESOLVE_RGBA8);
        Cmd->SrcWidth = Cmd->DstWidth = S->Width;
        Cmd->SrcHeight = Cmd->DstHeight = S->Height;
        Cmd->SrcPitchBytes = S->RowPitch;
        Cmd->DstPitchBytes = D->RowPitch;
        Cmd->CopyFormat = Ps4DxgiToPs4Format(ResolveFormat);
        Cmd->CopyBpp = Src->MsaaSamples;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress), Src->hAllocation, S->Offset, FALSE);
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress), Dst->hAllocation, D->Offset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
        Dev->CommandOffset += sizeof(*Cmd);
        Ps4MarkResourceQueued(Dev, Src);
        Ps4MarkResourceQueued(Dev, Dst);
        return;
    }

    if (Dst != NULL && Src != NULL && ResolveFormat != DXGI_FORMAT_UNKNOWN)
    {
        PS4_3D_FORMAT ResolvedPs4 = Ps4DxgiToPs4Format(ResolveFormat);
        if (ResolvedPs4 != PS4_3D_FMT_UNKNOWN &&
            (ResolvedPs4 != Src->Ps4Format || ResolvedPs4 != Dst->Ps4Format))
        {
            NeedConvert = TRUE;
        }
    }

    Ps4EmitCopyRegionInternal(
        Dev,
        Dst, DstSubresource, 0, 0, 0,
        Src, SrcSubresource, NULL, NeedConvert);
}

/* GenerateMips samples and renders in one format. B8G8R8X8_SRGB only exists for shader views;
 * the unused channel may hold anything, so its render format serves both. */
static ULONG
Ps4MipBlitFormat(ULONG ViewFormat)
{
    return ViewFormat == PS4_3D_FMT_B8G8R8X8_SRGB ? PS4_3D_FMT_B8G8R8A8_SRGB : ViewFormat;
}

static VOID APIENTRY
Ps4GenMips(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADERRESOURCEVIEW hShaderResourceView)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SRV *Srv = (PS4_D3D11_SRV *)hShaderResourceView.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;
    UINT a, m, LastArray, LastMip;

    if (Dev == NULL || Srv == NULL || Srv->Resource == NULL || Srv->IsBuffer)
        return;

    Res = Srv->Resource;
    if (Res->MipLevels <= 1U || Res->hAllocation == 0 || Res->IsBlockCompressed)
        return;
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication))
        return;

    LastArray = Srv->FirstArraySlice + (Srv->ArraySize ? Srv->ArraySize : 1U);
    if (LastArray > Res->ArraySize)
        LastArray = Res->ArraySize;

    LastMip = Srv->MostDetailedMip + (Srv->MipLevels ? Srv->MipLevels : Res->MipLevels);
    if (LastMip > Res->MipLevels)
        LastMip = Res->MipLevels;

    for (a = Srv->FirstArraySlice; a < LastArray; ++a)
    {
        for (m = Srv->MostDetailedMip; m + 1U < LastMip; ++m)
        {
            const PS4_D3D11_SUBRESOURCE *SrcSub = &Res->Subresources[m + a * Res->MipLevels];
            const PS4_D3D11_SUBRESOURCE *DstSub = &Res->Subresources[(m + 1U) + a * Res->MipLevels];
            BOOL IsVolume = (Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D);
            UINT z;

            if (!Ps4IsPitchAlignedForCb(DstSub->RowPitch, Res->BytesPerPixel))
                continue;

            for (z = 0; z < DstSub->Depth; ++z)
            {
                PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedCopy ? Ps4GetDrawPredicate(Dev) : NULL;
                UINT Bindings = Predicate ? 3U : 2U;
                UINT CmdOff;
                PS4_WDDM_3D_CMD *Cmd;
                if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
                    return;

                CmdOff = Dev->CommandOffset;
                Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
                Ps4InitCmdHeader(Cmd, IsVolume ? PS4_3D_OP_BLT_VOLUME_SLICE : PS4_3D_OP_BLT_CONVERT);
                Cmd->CopyFormat = Ps4MipBlitFormat((Srv->Ps4Format != PS4_3D_FMT_UNKNOWN) ? Srv->Ps4Format : Res->Ps4Format);
                Cmd->RtvFormat = Cmd->CopyFormat;
                Cmd->SrcPitchBytes = SrcSub->RowPitch;
                Cmd->DstPitchBytes = DstSub->RowPitch;
                Cmd->SrcWidth = SrcSub->Width;
                Cmd->SrcHeight = SrcSub->Height;
                Cmd->DstWidth = DstSub->Width;
                Cmd->DstHeight = DstSub->Height;
                Cmd->SrcRight = (LONG)SrcSub->Width;
                Cmd->SrcBottom = (LONG)SrcSub->Height;
                Cmd->DstRight = (LONG)DstSub->Width;
                Cmd->DstBottom = (LONG)DstSub->Height;
                Cmd->CopyWidth = DstSub->Width;
                Cmd->CopyHeight = DstSub->Height;
                Cmd->CopyBpp = Res->BytesPerPixel;
                Cmd->BltLinearFilter = 1;
                if (IsVolume)
                {
                    Cmd->BltVolume.SrcDepth = SrcSub->Depth |
                                              (Res->NativeMips ? PS4_3D_BLT_VOLUME_NATIVE : 0UL);
                    Cmd->BltVolume.DstDepth = DstSub->Depth;
                    Cmd->BltVolume.DstSlice = z;
                }

                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
                                Res->hAllocation, SrcSub->Offset, FALSE);
                Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                                Res->hAllocation, DstSub->Offset + z * DstSub->SlicePitch, TRUE);
                Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
                Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
                Ps4MarkResourceQueued(Dev, Res);
            }
        }
    }
}

/* ============================================================================
 * Views (SRV, RTV, DSV, UAV)
 * ============================================================================ */

static UINT Ps4NativeMipsSpan(const PS4_D3D11_SRV *Srv);

static SIZE_T APIENTRY
Ps4CalcPrivateShaderResourceViewSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreateSRV)
{
    (VOID)hDevice;
    (VOID)pCreateSRV;
    return sizeof(PS4_D3D11_SRV);
}

static BOOL
Ps4MsaaViewRangeValid(UINT ArraySize, UINT MipSlice, UINT FirstSlice, UINT SliceCount)
{
    return MipSlice == 0U && FirstSlice < ArraySize &&
           SliceCount != 0U && SliceCount <= ArraySize - FirstSlice;
}

static VOID APIENTRY
Ps4CreateShaderResourceView(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATESHADERRESOURCEVIEW *pCreateSRV,
    D3D10DDI_HSHADERRESOURCEVIEW hSRV,
    D3D10DDI_HRTSHADERRESOURCEVIEW hRTSRV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SRV *Srv = (PS4_D3D11_SRV *)hSRV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;

    (VOID)hRTSRV;
    if (Dev == NULL || Srv == NULL || pCreateSRV == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Res = (PS4_D3D11_RESOURCE *)pCreateSRV->hDrvResource.pDrvPrivate;
    ZeroMemory(Srv, sizeof(*Srv));
    Srv->Resource = Res;
    Srv->DxgiFormat = (pCreateSRV->Format != DXGI_FORMAT_UNKNOWN)
        ? pCreateSRV->Format : (Res ? Res->DxgiFormat : DXGI_FORMAT_UNKNOWN);
    Srv->Ps4Format = (Srv->DxgiFormat == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB)
        ? PS4_3D_FMT_B8G8R8X8_SRGB : Ps4DxgiToTextureFormat(Dev, Srv->DxgiFormat);
    Srv->Dimension = pCreateSRV->ResourceDimension;

    if (Res && Res->MsaaSamples)
    {
        ULONG DepthSrvFormat = (Res->BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) ?
            Ps4ExperimentalMsaaDepthResourceFormat(Dev, Res->DxgiFormat) : PS4_3D_FMT_UNKNOWN;
        ULONG PlaneFormat = Ps4MsaaDepthViewFormat(DepthSrvFormat, Srv->DxgiFormat);
        if (Srv->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
            (DepthSrvFormat != PS4_3D_FMT_UNKNOWN ?
             PlaneFormat == PS4_3D_FMT_UNKNOWN :
             !Ps4MsaaColorViewSupported(Dev, Res->DxgiFormat, Srv->DxgiFormat)) ||
            !(Res->BindFlags & D3D10_DDI_BIND_SHADER_RESOURCE))
        {
            Srv->Resource = NULL;
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (PlaneFormat != PS4_3D_FMT_UNKNOWN)
            Srv->Ps4Format = PlaneFormat;
        Srv->MipLevels = Srv->ArraySize = 1U;
        if (Res->ArraySize > 1U)
        {
            UINT First = pCreateSRV->Tex2D.FirstArraySlice;
            UINT Count = pCreateSRV->Tex2D.ArraySize;
            if (Count == UINT_MAX && First < Res->ArraySize)
                Count = Res->ArraySize - First;
            if ((!Dev->HasMsaaTargets &&
                 (!Dev->HasExperimentalMsaaArray || DepthSrvFormat != PS4_3D_FMT_UNKNOWN)) ||
                (pCreateSRV->Tex2D.MipLevels > 1U && pCreateSRV->Tex2D.MipLevels != UINT_MAX) ||
                !Ps4MsaaViewRangeValid(Res->ArraySize, pCreateSRV->Tex2D.MostDetailedMip, First, Count))
            {
                Srv->Resource = NULL;
                Ps4SetError(Dev, E_INVALIDARG);
                return;
            }
            Srv->Subresource = Srv->FirstArraySlice = First;
            Srv->ArraySize = Count;
        }
        return;
    }

    switch (pCreateSRV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_BUFFER:
            Srv->IsBuffer = TRUE;
            Srv->FirstElement = pCreateSRV->Buffer.FirstElement;
            Srv->NumElements = pCreateSRV->Buffer.NumElements;
            if (Res != NULL &&
                ((Res->MiscFlags & D3D11_DDI_RESOURCE_MISC_BUFFER_STRUCTURED) != 0 ||
                 (Srv->DxgiFormat == DXGI_FORMAT_UNKNOWN && Res->StructureByteStride > 0U)))
            {
                Srv->IsStructuredBuffer = TRUE;
                Srv->ElementStride = Res->StructureByteStride ? Res->StructureByteStride : 4U;
                Srv->Ps4Format = PS4_3D_FMT_R32_UINT;
            }
            else
            {
                Srv->ElementStride = Ps4DxgiFormatBpp(Srv->DxgiFormat);
            }
            break;

        case D3D11DDIRESOURCE_BUFFEREX:
            Srv->IsBuffer = TRUE;
            Srv->FirstElement = pCreateSRV->BufferEx.FirstElement;
            Srv->NumElements = pCreateSRV->BufferEx.NumElements;
            if ((pCreateSRV->BufferEx.Flags & 0x1U) != 0)
            {
                /* D3D11_BUFFEREX_SRV_FLAG_RAW: ByteAddressBuffer (4-byte elements) */
                Srv->IsRawBuffer = TRUE;
                Srv->ElementStride = 4U;
                Srv->Ps4Format = PS4_3D_FMT_R32_UINT;
            }
            else if (Res != NULL &&
                     ((Res->MiscFlags & D3D11_DDI_RESOURCE_MISC_BUFFER_STRUCTURED) != 0 ||
                      (Srv->DxgiFormat == DXGI_FORMAT_UNKNOWN && Res->StructureByteStride > 0U)))
            {
                Srv->IsStructuredBuffer = TRUE;
                Srv->ElementStride = Res->StructureByteStride ? Res->StructureByteStride : 4U;
                Srv->Ps4Format = PS4_3D_FMT_R32_UINT;
            }
            else
            {
                Srv->ElementStride = (Srv->DxgiFormat == DXGI_FORMAT_UNKNOWN)
                    ? 4U : Ps4DxgiFormatBpp(Srv->DxgiFormat);
            }
            break;

        case D3D10DDIRESOURCE_TEXTURE1D:
            Srv->MostDetailedMip = pCreateSRV->Tex1D.MostDetailedMip;
            Srv->MipLevels = pCreateSRV->Tex1D.MipLevels;
            Srv->FirstArraySlice = pCreateSRV->Tex1D.FirstArraySlice;
            Srv->ArraySize = pCreateSRV->Tex1D.ArraySize;
            break;

        case D3D10DDIRESOURCE_TEXTURE2D:
            Srv->MostDetailedMip = pCreateSRV->Tex2D.MostDetailedMip;
            Srv->MipLevels = pCreateSRV->Tex2D.MipLevels;
            Srv->FirstArraySlice = pCreateSRV->Tex2D.FirstArraySlice;
            Srv->ArraySize = pCreateSRV->Tex2D.ArraySize;
            break;

        case D3D10DDIRESOURCE_TEXTURE3D:
            Srv->MostDetailedMip = pCreateSRV->Tex3D.MostDetailedMip;
            Srv->MipLevels = pCreateSRV->Tex3D.MipLevels;
            Srv->FirstArraySlice = 0;
            Srv->ArraySize = 1;
            break;

        case D3D10DDIRESOURCE_TEXTURECUBE:
            Srv->MostDetailedMip = pCreateSRV->TexCube.MostDetailedMip;
            Srv->MipLevels = pCreateSRV->TexCube.MipLevels;
            Srv->FirstArraySlice = pCreateSRV->TexCube.First2DArrayFace;
            if (pCreateSRV->TexCube.NumCubes == 0U ||
                pCreateSRV->TexCube.NumCubes == 0xFFFFFFFFU)
            {
                UINT Rem = (Res != NULL && Res->ArraySize > Srv->FirstArraySlice)
                    ? (Res->ArraySize - Srv->FirstArraySlice) : 6U;
                Srv->ArraySize = (Rem >= 6U) ? ((Rem / 6U) * 6U) : 6U;
            }
            else
            {
                Srv->ArraySize = pCreateSRV->TexCube.NumCubes * 6U;
            }
            break;

        default:
            break;
    }

    if (Srv->IsBuffer && !Srv->IsRawBuffer && !Srv->IsStructuredBuffer)
        Srv->Ps4Format = Ps4DxgiToPs4Format(Srv->DxgiFormat);

    if (Res != NULL && !Srv->IsBuffer)
    {
        UINT SubIdx;
        if (Srv->MostDetailedMip >= Res->MipLevels)
            Srv->MostDetailedMip = 0;
        if (Srv->MipLevels == 0U || Srv->MipLevels == 0xFFFFFFFFU ||
            Srv->MostDetailedMip + Srv->MipLevels > Res->MipLevels)
        {
            Srv->MipLevels = Res->MipLevels - Srv->MostDetailedMip;
        }
        if (Srv->FirstArraySlice >= Res->ArraySize)
            Srv->FirstArraySlice = 0;
        if (Srv->ArraySize == 0U || Srv->ArraySize == 0xFFFFFFFFU ||
            Srv->FirstArraySlice + Srv->ArraySize > Res->ArraySize)
        {
            Srv->ArraySize = Res->ArraySize - Srv->FirstArraySlice;
        }
        SubIdx = Srv->MostDetailedMip + Srv->FirstArraySlice * Res->MipLevels;
        Srv->Subresource = (SubIdx < Res->SubresourceCount) ? SubIdx : 0;
    }

    if (Res != NULL && Res->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT)
    {
        if (Res->DxgiFormat != DXGI_FORMAT_R32G8X24_TYPELESS ||
            (Srv->DxgiFormat != DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS &&
             Srv->DxgiFormat != DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) ||
            (Srv->Dimension != D3D10DDIRESOURCE_TEXTURE1D && Srv->Dimension != D3D10DDIRESOURCE_TEXTURE2D &&
             Srv->Dimension != D3D10DDIRESOURCE_TEXTURECUBE) ||
            (Srv->ArraySize != 1U && Res->Subresources[Srv->Subresource].StencilOffset == 0U))
        {
            Srv->Resource = NULL;
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Srv->Ps4Format = (Srv->DxgiFormat == DXGI_FORMAT_X32_TYPELESS_G8X24_UINT)
            ? PS4_3D_FMT_S8_UINT_IN_Y : PS4_3D_FMT_D32_FLOAT;
    }
    /* D24S8 has the planes of D32S8, and the depth plane is what the format of the resource describes. */
    else if (Res != NULL && Res->Ps4Format == PS4_3D_FMT_D24_UNORM_S8_UINT &&
             Srv->DxgiFormat == DXGI_FORMAT_X24_TYPELESS_G8_UINT)
    {
        if (Srv->ArraySize != 1U && Res->Subresources[Srv->Subresource].StencilOffset == 0U)
        {
            Srv->Resource = NULL;
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Srv->Ps4Format = PS4_3D_FMT_S8_UINT_IN_Y;
    }
    /* Without the native layout, a view only reaches its first level. */
    if (Res != NULL && Res->DepthTiled && !Res->NativeDepth)
        Srv->MipLevels = 1U;
    if (Res != NULL && !Srv->IsBuffer && (Res->NativeMips || Res->NativeMip2d || Res->NativeDepth))
        Srv->NativeSpan = Ps4NativeMipsSpan(Srv);
}

static VOID APIENTRY
Ps4DestroyShaderResourceView(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADERRESOURCEVIEW hSRV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SRV *Srv = (PS4_D3D11_SRV *)hSRV.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Srv == NULL)
        return;

    for (i = 0; i < PS4_D3D11_MAX_SRVS; ++i)
    {
        if (Dev->VsSrvs[i] == Srv) Dev->VsSrvs[i] = NULL;
        if (Dev->GsSrvs[i] == Srv) Dev->GsSrvs[i] = NULL;
        if (Dev->HsSrvs[i] == Srv) Dev->HsSrvs[i] = NULL;
        if (Dev->DsSrvs[i] == Srv) Dev->DsSrvs[i] = NULL;
        if (Dev->PsSrvs[i] == Srv) Dev->PsSrvs[i] = NULL;
        if (Dev->CsSrvs[i] == Srv) Dev->CsSrvs[i] = NULL;
    }
    Srv->Resource = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateRenderTargetViewSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATERENDERTARGETVIEW *pCreateRTV)
{
    (VOID)hDevice;
    (VOID)pCreateRTV;
    return sizeof(PS4_D3D11_RTV);
}

static VOID APIENTRY
Ps4CreateRenderTargetView(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATERENDERTARGETVIEW *pCreateRTV,
    D3D10DDI_HRENDERTARGETVIEW hRTV,
    D3D10DDI_HRTRENDERTARGETVIEW hRTRTV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RTV *Rtv = (PS4_D3D11_RTV *)hRTV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;

    (VOID)hRTRTV;
    if (Dev == NULL || Rtv == NULL || pCreateRTV == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Res = (PS4_D3D11_RESOURCE *)pCreateRTV->hDrvResource.pDrvPrivate;
    ZeroMemory(Rtv, sizeof(*Rtv));
    Rtv->Resource = Res;
    Rtv->WSize = 1;
    Rtv->DxgiFormat = (pCreateRTV->Format != DXGI_FORMAT_UNKNOWN)
        ? pCreateRTV->Format : (Res ? Res->DxgiFormat : DXGI_FORMAT_UNKNOWN);
    Rtv->Ps4Format = Ps4DxgiToPs4Format(Rtv->DxgiFormat);
    Rtv->Dimension = pCreateRTV->ResourceDimension;

    if (Res && Res->MsaaSamples &&
        (Ps4WddmIsMsaaStandardPatternFormat(Res->Ps4Format) || Rtv->DxgiFormat != Res->DxgiFormat) &&
        (!Ps4MsaaColorViewSupported(Dev, Res->DxgiFormat, Rtv->DxgiFormat) || Rtv->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
         !(Res->BindFlags & D3D10_DDI_BIND_RENDER_TARGET) ||
         !Ps4MsaaViewRangeValid(Res->ArraySize, pCreateRTV->Tex2D.MipSlice,
                                pCreateRTV->Tex2D.FirstArraySlice, pCreateRTV->Tex2D.ArraySize)))
    {
        Rtv->Resource = NULL;
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    if (Res && Res->MsaaSamples && Res->ArraySize > 1U &&
        (Rtv->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
         !Ps4MsaaViewRangeValid(Res->ArraySize, pCreateRTV->Tex2D.MipSlice,
                                pCreateRTV->Tex2D.FirstArraySlice, pCreateRTV->Tex2D.ArraySize)))
    {
        Rtv->Resource = NULL;
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    switch (pCreateRTV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_TEXTURE1D:
            Rtv->MipSlice = pCreateRTV->Tex1D.MipSlice;
            Rtv->FirstArraySlice = pCreateRTV->Tex1D.FirstArraySlice;
            Rtv->ArraySize = pCreateRTV->Tex1D.ArraySize;
            break;
        case D3D10DDIRESOURCE_TEXTURE2D:
            Rtv->MipSlice = pCreateRTV->Tex2D.MipSlice;
            Rtv->FirstArraySlice = pCreateRTV->Tex2D.FirstArraySlice;
            Rtv->ArraySize = pCreateRTV->Tex2D.ArraySize;
            break;
        case D3D10DDIRESOURCE_TEXTURE3D:
        {
            const UINT Mip = pCreateRTV->Tex3D.MipSlice;
            const UINT FirstW = pCreateRTV->Tex3D.FirstW;
            UINT Depth, WSize;
            if (Res == NULL || Res->Dimension != D3D10DDIRESOURCE_TEXTURE3D || Mip >= Res->MipLevels)
                goto InvalidVolumeView;
            Depth = Res->Subresources[Mip].Depth;
            if (FirstW >= Depth)
                goto InvalidVolumeView;
            WSize = pCreateRTV->Tex3D.WSize;
            if (WSize == UINT_MAX)
                WSize = Depth - FirstW;
            if (WSize == 0 || WSize > Depth - FirstW)
                goto InvalidVolumeView;
            Rtv->MipSlice = Mip;
            Rtv->ArraySize = 1;
            Rtv->FirstW = FirstW;
            Rtv->WSize = WSize;
            break;
        }
        case D3D10DDIRESOURCE_TEXTURECUBE:
            Rtv->MipSlice = pCreateRTV->TexCube.MipSlice;
            Rtv->FirstArraySlice = pCreateRTV->TexCube.FirstArraySlice;
            Rtv->ArraySize = pCreateRTV->TexCube.ArraySize;
            break;
        default:
            break;
    }

    if (Res != NULL)
    {
        UINT SubIdx = Rtv->MipSlice + Rtv->FirstArraySlice * Res->MipLevels;
        Rtv->Subresource = (SubIdx < Res->SubresourceCount) ? SubIdx : 0;
    }
    return;

InvalidVolumeView:
    Rtv->Resource = NULL;
    Ps4SetError(Dev, E_INVALIDARG);
}

static VOID APIENTRY
Ps4DestroyRenderTargetView(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRENDERTARGETVIEW hRTV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RTV *Rtv = (PS4_D3D11_RTV *)hRTV.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Rtv == NULL)
        return;

    for (i = 0; i < PS4_D3D11_MAX_RTVS; ++i)
        if (Dev->Rtvs[i] == Rtv) Dev->Rtvs[i] = NULL;
    Rtv->Resource = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateDepthStencilViewSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreateDSV)
{
    (VOID)hDevice;
    (VOID)pCreateDSV;
    return sizeof(PS4_D3D11_DSV);
}

static VOID APIENTRY
Ps4CreateDepthStencilView(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEDEPTHSTENCILVIEW *pCreateDSV,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV,
    D3D10DDI_HRTDEPTHSTENCILVIEW hRTDSV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_DSV *Dsv = (PS4_D3D11_DSV *)hDSV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;

    (VOID)hRTDSV;
    if (Dev == NULL || Dsv == NULL || pCreateDSV == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Res = (PS4_D3D11_RESOURCE *)pCreateDSV->hDrvResource.pDrvPrivate;
    ZeroMemory(Dsv, sizeof(*Dsv));
    Dsv->Resource = Res;
    Dsv->DxgiFormat = (pCreateDSV->Format != DXGI_FORMAT_UNKNOWN)
        ? pCreateDSV->Format : (Res ? Res->DxgiFormat : DXGI_FORMAT_UNKNOWN);
    Dsv->Ps4Format = Ps4DxgiToPs4Format(Dsv->DxgiFormat);
    Dsv->Dimension = pCreateDSV->ResourceDimension;
    Dsv->Flags = pCreateDSV->Flags;

    if (Res && Res->MsaaSamples &&
        Ps4MsaaTypelessDsvFormat(Res->DxgiFormat) != DXGI_FORMAT_UNKNOWN &&
        (Dsv->DxgiFormat != Ps4MsaaTypelessDsvFormat(Res->DxgiFormat) ||
         Dsv->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
         (Ps4WddmDsvHasStencil(Res->Ps4Format) &&
          !Ps4MsaaViewRangeValid(Res->ArraySize, pCreateDSV->Tex2D.MipSlice,
                                 pCreateDSV->Tex2D.FirstArraySlice, pCreateDSV->Tex2D.ArraySize))))
    {
        Dsv->Resource = NULL;
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    if (Res && Res->MsaaSamples && Res->ArraySize > 1U)
    {
        if (Dsv->Dimension != D3D10DDIRESOURCE_TEXTURE2D ||
            (Dsv->DxgiFormat != Res->DxgiFormat &&
             Ps4MsaaTypelessDsvFormat(Res->DxgiFormat) == DXGI_FORMAT_UNKNOWN) ||
            !Ps4MsaaViewRangeValid(Res->ArraySize, pCreateDSV->Tex2D.MipSlice,
                                  pCreateDSV->Tex2D.FirstArraySlice, pCreateDSV->Tex2D.ArraySize))
        {
            Dsv->Resource = NULL;
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (pCreateDSV->Tex2D.ArraySize != 1U && !Dev->HasMsaaTargets)
        {
            Dsv->Resource = NULL;
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
    }

    if (Dsv->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT &&
        (Res == NULL || Res->Ps4Format != Dsv->Ps4Format))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    switch (pCreateDSV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_TEXTURE1D:
            Dsv->MipSlice = pCreateDSV->Tex1D.MipSlice;
            Dsv->FirstArraySlice = pCreateDSV->Tex1D.FirstArraySlice;
            Dsv->ArraySize = pCreateDSV->Tex1D.ArraySize;
            break;
        case D3D10DDIRESOURCE_TEXTURE2D:
            Dsv->MipSlice = pCreateDSV->Tex2D.MipSlice;
            Dsv->FirstArraySlice = pCreateDSV->Tex2D.FirstArraySlice;
            Dsv->ArraySize = pCreateDSV->Tex2D.ArraySize;
            break;
        case D3D10DDIRESOURCE_TEXTURECUBE:
            Dsv->MipSlice = pCreateDSV->TexCube.MipSlice;
            Dsv->FirstArraySlice = pCreateDSV->TexCube.FirstArraySlice;
            Dsv->ArraySize = pCreateDSV->TexCube.ArraySize;
            break;
        default:
            break;
    }

    if (Res != NULL)
    {
        UINT SubIdx = Dsv->MipSlice + Dsv->FirstArraySlice * Res->MipLevels;
        Dsv->Subresource = (SubIdx < Res->SubresourceCount) ? SubIdx : 0;
    }
}

static VOID APIENTRY
Ps4DestroyDepthStencilView(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_DSV *Dsv = (PS4_D3D11_DSV *)hDSV.pDrvPrivate;

    if (Dev == NULL || Dsv == NULL)
        return;

    if (Dev->Dsv == Dsv)
        Dev->Dsv = NULL;
    Dsv->Resource = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateUnorderedAccessViewSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *pCreateUAV)
{
    (VOID)hDevice;
    (VOID)pCreateUAV;
    return sizeof(PS4_D3D11_UAV);
}

static BOOL
Ps4QueueCounterReset(PS4_D3D11_DEVICE *Dev, PS4_D3D11_UAV *Uav, UINT Count)
{
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;

    if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), 1U, 1U))
        return FALSE;

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_UAV);
    Cmd->CsUavs[0].Flags = PS4_3D_SRV_FLAG_BUFFER;
    Cmd->CsUavs[0].Format = PS4_3D_FMT_R32_UINT;
    Cmd->CsUavs[0].ByteSize = PS4_3D_CS_COUNTER_BYTES;
    Cmd->ClearUavUint[0] = Count;
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                    Uav->hCounterAllocation, 0, TRUE);
    Uav->CounterLastQueuedBatch = Dev->CurrentBatch;
    Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
    return TRUE;
}

static VOID APIENTRY
Ps4CreateUnorderedAccessView(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEUNORDEREDACCESSVIEW *pCreateUAV,
    D3D11DDI_HUNORDEREDACCESSVIEW hUAV,
    D3D11DDI_HRTUNORDEREDACCESSVIEW hRTUAV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_UAV *Uav = (PS4_D3D11_UAV *)hUAV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;

    (VOID)hRTUAV;
    if (Dev == NULL || Uav == NULL || pCreateUAV == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Res = (PS4_D3D11_RESOURCE *)pCreateUAV->hDrvResource.pDrvPrivate;
    ZeroMemory(Uav, sizeof(*Uav));
    if (Res && Res->MsaaSamples)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Uav->Resource = Res;
    Uav->DxgiFormat = (pCreateUAV->Format != DXGI_FORMAT_UNKNOWN)
        ? pCreateUAV->Format : (Res ? Res->DxgiFormat : DXGI_FORMAT_UNKNOWN);
    Uav->Ps4Format = Ps4DxgiToPs4Format(Uav->DxgiFormat);
    Uav->Dimension = pCreateUAV->ResourceDimension;

    switch (pCreateUAV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_BUFFER:
        case D3D11DDIRESOURCE_BUFFEREX:
            Uav->IsBuffer = TRUE;
            Uav->FirstElement = pCreateUAV->Buffer.FirstElement;
            Uav->NumElements = pCreateUAV->Buffer.NumElements;
            Uav->BufferFlags = pCreateUAV->Buffer.Flags;
            if ((pCreateUAV->Buffer.Flags & 0x1U) != 0)
            {
                /* D3D11_BUFFER_UAV_FLAG_RAW: RWByteAddressBuffer (4-byte elements) */
                Uav->IsRawBuffer = TRUE;
                Uav->ElementStride = 4U;
                Uav->Ps4Format = PS4_3D_FMT_R32_UINT;
            }
            else if (Res != NULL &&
                     ((Res->MiscFlags & D3D11_DDI_RESOURCE_MISC_BUFFER_STRUCTURED) != 0 ||
                      (Uav->DxgiFormat == DXGI_FORMAT_UNKNOWN && Res->StructureByteStride > 0U)))
            {
                Uav->IsStructuredBuffer = TRUE;
                Uav->ElementStride = Res->StructureByteStride ? Res->StructureByteStride : 4U;
                Uav->Ps4Format = PS4_3D_FMT_R32_UINT;
            }
            else
            {
                Uav->ElementStride = (Uav->DxgiFormat == DXGI_FORMAT_UNKNOWN)
                    ? 4U : Ps4DxgiFormatBpp(Uav->DxgiFormat);
            }
            break;

        case D3D10DDIRESOURCE_TEXTURE1D:
            Uav->MipSlice = pCreateUAV->Tex1D.MipSlice;
            Uav->FirstArraySlice = pCreateUAV->Tex1D.FirstArraySlice;
            Uav->ArraySize = pCreateUAV->Tex1D.ArraySize;
            break;

        case D3D10DDIRESOURCE_TEXTURE2D:
            Uav->MipSlice = pCreateUAV->Tex2D.MipSlice;
            Uav->FirstArraySlice = pCreateUAV->Tex2D.FirstArraySlice;
            Uav->ArraySize = pCreateUAV->Tex2D.ArraySize;
            break;

        case D3D10DDIRESOURCE_TEXTURE3D:
            Uav->MipSlice = pCreateUAV->Tex3D.MipSlice;
            Uav->FirstArraySlice = 0;
            Uav->ArraySize = 1;
            Uav->FirstW = pCreateUAV->Tex3D.FirstW;
            Uav->WSize = pCreateUAV->Tex3D.WSize;
            break;

        default:
            break;
    }

    if (Res != NULL && !Uav->IsBuffer)
    {
        UINT SubIdx;
        if (Uav->MipSlice >= Res->MipLevels)
            Uav->MipSlice = 0;
        if (Uav->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
        {
            const PS4_D3D11_SUBRESOURCE *Sub;
            Uav->FirstArraySlice = 0;
            Uav->ArraySize = 1;
            SubIdx = Uav->MipSlice;
            Uav->Subresource = (SubIdx < Res->SubresourceCount) ? SubIdx : 0;
            Sub = &Res->Subresources[Uav->Subresource];
            if (Uav->FirstW >= Sub->Depth)
                Uav->FirstW = 0;
            if (Uav->WSize == 0U || Uav->WSize == 0xFFFFFFFFU ||
                Uav->FirstW + Uav->WSize > Sub->Depth)
            {
                Uav->WSize = (Sub->Depth > Uav->FirstW) ? (Sub->Depth - Uav->FirstW) : 1U;
            }
        }
        else
        {
            if (Uav->FirstArraySlice >= Res->ArraySize)
                Uav->FirstArraySlice = 0;
            if (Uav->ArraySize == 0U || Uav->ArraySize == 0xFFFFFFFFU ||
                Uav->FirstArraySlice + Uav->ArraySize > Res->ArraySize)
            {
                Uav->ArraySize = Res->ArraySize - Uav->FirstArraySlice;
            }
            SubIdx = Uav->MipSlice + Uav->FirstArraySlice * Res->MipLevels;
            Uav->Subresource = (SubIdx < Res->SubresourceCount) ? SubIdx : 0;
        }
    }

    if ((Uav->BufferFlags & (PS4_D3D11_UAV_FLAG_APPEND | PS4_D3D11_UAV_FLAG_COUNTER)) != 0)
    {
        HRESULT Hr;

        if (!Uav->IsStructuredBuffer)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        Hr = Ps4AllocateStandaloneLinear(Dev, PS4_3D_CS_COUNTER_BYTES, &Uav->hCounterAllocation, NULL);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        if (!Ps4QueueCounterReset(Dev, Uav, 0))
        {
            Ps4DeallocateStandalone(Dev, Uav->hCounterAllocation);
            Uav->hCounterAllocation = 0;
            Ps4SetError(Dev, E_FAIL);
        }
    }
}

static VOID APIENTRY
Ps4DestroyUnorderedAccessView(
    D3D10DDI_HDEVICE hDevice,
    D3D11DDI_HUNORDEREDACCESSVIEW hUAV)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_UAV *Uav = (PS4_D3D11_UAV *)hUAV.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Uav == NULL)
        return;

    for (i = 0; i < PS4_D3D11_MAX_UAVS; ++i)
    {
        if (Dev->CsUavs[i] == Uav) Dev->CsUavs[i] = NULL;
        if (Dev->PsUavs[i] == Uav) Dev->PsUavs[i] = NULL;
    }
    if (Uav->hCounterAllocation != 0)
    {
        if (Dev->CommandOffset != 0 && Uav->CounterLastQueuedBatch == Dev->CurrentBatch)
        {
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DESTROY, 1);
            (VOID)Ps4FlushCommandBuffer(Dev);
        }
        Ps4DeallocateStandalone(Dev, Uav->hCounterAllocation);
        Uav->hCounterAllocation = 0;
    }
    Uav->Resource = NULL;
}

/* ============================================================================
 * Element Layouts, Shaders, and Pipeline State Objects
 * ============================================================================ */

static SIZE_T APIENTRY
Ps4CalcPrivateElementLayoutSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEELEMENTLAYOUT *pCreateLayout)
{
    (VOID)hDevice;
    (VOID)pCreateLayout;
    return sizeof(PS4_D3D11_ELEMENT_LAYOUT);
}

static VOID APIENTRY
Ps4CreateElementLayout(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEELEMENTLAYOUT *pCreateLayout,
    D3D10DDI_HELEMENTLAYOUT hLayout,
    D3D10DDI_HRTELEMENTLAYOUT hRTLayout)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_ELEMENT_LAYOUT *Layout = (PS4_D3D11_ELEMENT_LAYOUT *)hLayout.pDrvPrivate;
    UINT i, Count;

    (VOID)hRTLayout;
    if (Dev == NULL || Layout == NULL || pCreateLayout == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    ZeroMemory(Layout, sizeof(*Layout));
    Count = pCreateLayout->NumElements;
    if (Count > PS4_GCN_MAX_INPUT_ELEMENTS)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    for (i = 0; i < Count; ++i)
    {
        const D3D10DDIARG_INPUT_ELEMENT_DESC *Src = &pCreateLayout->pVertexElements[i];
        PS4_GCN_INPUT_ELEMENT *Dst = &Layout->Elements[i];
        Dst->InputSlot = Src->InputSlot;
        Dst->AlignedByteOffset = Src->AlignedByteOffset;
        Dst->DxgiFormat = (uint32_t)Src->Format;
        Dst->InputRegister = Src->InputRegister;
        Dst->InputSlotClass = (Src->InputSlotClass == D3D10_DDI_INPUT_PER_INSTANCE_DATA) ? 1U : 0U;
        Dst->InstanceStepRate = Src->InstanceDataStepRate;
    }
    Layout->NumElements = Count;
    Layout->LayoutHash = Ps4HashInputElements(Layout->Elements, Count);
}

static VOID APIENTRY
Ps4DestroyElementLayout(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HELEMENTLAYOUT hLayout)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_ELEMENT_LAYOUT *Layout = (PS4_D3D11_ELEMENT_LAYOUT *)hLayout.pDrvPrivate;

    if (Dev != NULL && Dev->InputLayout == Layout)
        Dev->InputLayout = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateShaderSize(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    (VOID)hDevice;
    (VOID)pCode;
    (VOID)pSignatures;
    return sizeof(PS4_D3D11_SHADER);
}

static SIZE_T APIENTRY
Ps4CalcPrivateTessellationShaderSize(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *pSignatures)
{
    (VOID)hDevice;
    (VOID)pCode;
    (VOID)pSignatures;
    return sizeof(PS4_D3D11_SHADER);
}

static SIZE_T APIENTRY
Ps4CalcPrivateGeometryShaderWithStreamOutput(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pCreateGS,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    (VOID)hDevice;
    (VOID)pCreateGS;
    (VOID)pSignatures;
    return sizeof(PS4_D3D11_SHADER);
}

static VOID
Ps4InitShaderBytecode(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Shader,
    PS4_GCN_STAGE Stage,
    const UINT *pCode,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    UINT Dwords;

    ZeroMemory(Shader, sizeof(*Shader));
    Shader->Stage = Stage;
    Shader->IsSupportedStage = TRUE;

    if (pCode == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    /*
     * D3D10/11 DDI passes raw SHDR/SHEX bytecode tokens (pCode[0] = version,
     * pCode[1] = total dword count). Defensively also accept a full 'DXBC'
     * container header (pCode[0] == 'DXBC', pCode[6] = byte length).
     */
    if (pCode[0] == 0x43425844U)
        Dwords = (pCode[6] + 3U) / 4U;
    else
        Dwords = pCode[1];

    if (Dwords < 2U || Dwords > (4U * 1024U * 1024U))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Shader->CodeCopy = (UINT *)Ps4Alloc((SIZE_T)Dwords * sizeof(UINT));
    if (Shader->CodeCopy == NULL)
    {
        Ps4SetError(Dev, E_OUTOFMEMORY);
        return;
    }
    memcpy(Shader->CodeCopy, pCode, (SIZE_T)Dwords * sizeof(UINT));
    Shader->CodeDwords = Dwords;

    if (pSignatures11_1 != NULL)
        Ps4CopySignatures11_1(pSignatures11_1, Shader);
    else
        Ps4CopySignatures(pSignatures, Shader);
    if (pCode[0] == 0x43425844U)
        (VOID)Ps4GcnReadDxbcLinkageSignature(
            (const uint8_t *)pCode,
            (uint32_t)(Dwords * sizeof(UINT)),
            Stage,
            &Shader->LinkageSignature);
    /* A container this parser rejects has no interfaces; compilation reports it. */
    if (Ps4GcnReadDynamicLinkage(Shader->CodeCopy, Shader->CodeDwords,
                                 &Shader->InterfaceCount) != 0)
        Shader->InterfaceCount = 0;
}

static VOID
Ps4CreateVertexShaderCommon(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;

    (VOID)hRTShader;
    if (Dev == NULL || Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Ps4InitShaderBytecode(
        Dev, Shader, PS4_GCN_STAGE_VS,
        pCode, pSignatures, pSignatures11_1);
    if (Shader->CodeCopy == NULL)
        return;

    /*
     * Compile input-less vertex shaders immediately (e.g. DWM's SV_VertexID
     * QuadVS). Vertex shaders consuming vertex buffer inputs are compiled and
     * cached per bound InputLayout on first draw.
     */
    if (!Shader->HasVertexInputs && Shader->InterfaceCount == 0U)
    {
        HRESULT Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0, 0, FALSE, NULL, &Shader->DefaultVariant);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
    }
}

static VOID APIENTRY
Ps4CreateVertexShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    Ps4CreateVertexShaderCommon(
        hDevice, pCode, hShader, hRTShader,
        pSignatures, NULL);
}

static VOID
Ps4CreatePixelShaderCommon(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
    HRESULT Hr;

    (VOID)hRTShader;
    if (Dev == NULL || Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Ps4InitShaderBytecode(
        Dev, Shader, PS4_GCN_STAGE_PS,
        pCode, pSignatures, pSignatures11_1);
    if (Shader->CodeCopy == NULL)
        return;

    if (Shader->InterfaceCount == 0U)
    {
        Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0, PS4_GCN_COMPILE_MRT0_ONLY, FALSE, NULL, &Shader->DefaultVariant);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
    }
}

static VOID APIENTRY
Ps4CreatePixelShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    Ps4CreatePixelShaderCommon(
        hDevice, pCode, hShader, hRTShader,
        pSignatures, NULL);
}

/* Compiles the code of Source as a geometry shader without stream output, whose output stream
 * Stream reaches the rasterizer. */
static HRESULT
Ps4BuildGeometryPrograms(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Shader,
    const PS4_D3D11_SHADER *Source,
    UINT Stream)
{
    PS4_GCN_PROGRAM GsProg, CopyVsProg;
    PS4_GCN_POINT_GS_LAYOUT Layout;
    HRESULT Hr;

    ZeroMemory(&GsProg, sizeof(GsProg));
    ZeroMemory(&CopyVsProg, sizeof(CopyVsProg));
    if (Ps4GcnCompileDxbcGsRasterStream(Source->CodeCopy, Source->CodeDwords, Stream, &Layout,
                                        &GsProg, &CopyVsProg) != 0 ||
        /* Output streams above zero share the qualification of stream output. */
        (Layout.GsVertexDwords > 0xFFU && !Dev->HasPrivateGsSo) ||
        !Ps4SrvSlotsSupported(Dev, &GsProg))
    {
        Ps4DumpFailedDxbc(Source, 0, &GsProg);
        Hr = E_NOTIMPL;
    }
    else
    {
        Hr = Ps4InstallShaderProgram(Dev, &GsProg, NULL, 0, 0, 0, FALSE, NULL,
                                     &Shader->DefaultVariant);
        if (SUCCEEDED(Hr))
            Hr = Ps4InstallShaderProgram(Dev, &CopyVsProg, NULL, 0, 0, 0, FALSE, NULL,
                                         &Shader->GsCopyVsVariant);
        if (SUCCEEDED(Hr))
        {
            Shader->PointGsLayout = Layout;
            Shader->GsSource = Source;
            Shader->GsStream = Stream;
            (VOID)Ps4GcnReadAdvancedStageInfo(Source->CodeCopy, Source->CodeDwords,
                                              &Shader->AdvancedInfo);
        }
        else
        {
            Ps4DestroyShaderVariant(Dev, &Shader->DefaultVariant);
            Ps4DestroyShaderVariant(Dev, &Shader->GsCopyVsVariant);
        }
    }
    Shader->IsSupportedStage = SUCCEEDED(Hr);
    Ps4GcnFreeProgram(&GsProg);
    Ps4GcnFreeProgram(&CopyVsProg);
    return Hr;
}

/* The copy VS of Gs that drops all primitives outside one layer, or NULL. */
static PS4_D3D11_SHADER_VARIANT *
Ps4GetLayerCopyVs(PS4_D3D11_DEVICE *Dev, PS4_D3D11_SHADER *Gs, UINT Layer)
{
    PS4_D3D11_LAYER_COPY *Copy;
    PS4_GCN_PROGRAM Prog;
    HRESULT Hr = E_NOTIMPL;

    for (Copy = Gs->LayerCopies; Copy != NULL; Copy = Copy->Next)
        if (Copy->Layer == Layer)
            return &Copy->CopyVs;
    Copy = (PS4_D3D11_LAYER_COPY *)Ps4Alloc(sizeof(*Copy));
    if (Copy == NULL)
    {
        Ps4SetError(Dev, E_OUTOFMEMORY);
        return NULL;
    }
    ZeroMemory(&Prog, sizeof(Prog));
    if (Gs->GsSource != NULL &&
        Ps4GcnCompileDxbcGsLayer(Gs->GsSource->CodeCopy, Gs->GsSource->CodeDwords, Gs->GsStream,
                                 Layer, &Prog) == 0)
        Hr = Ps4InstallShaderProgram(Dev, &Prog, NULL, 0, 0, 0, FALSE, NULL, &Copy->CopyVs);
    Ps4GcnFreeProgram(&Prog);
    if (FAILED(Hr))
    {
        Ps4Free(Copy);
        Ps4SetError(Dev, Hr);
        return NULL;
    }
    Copy->Layer = Layer;
    Copy->Next = Gs->LayerCopies;
    Gs->LayerCopies = Copy;
    return &Copy->CopyVs;
}

static VOID
Ps4DestroyLayerCopies(PS4_D3D11_DEVICE *Dev, PS4_D3D11_SHADER *Shader)
{
    while (Shader->LayerCopies != NULL)
    {
        PS4_D3D11_LAYER_COPY *Copy = Shader->LayerCopies;

        Shader->LayerCopies = Copy->Next;
        Ps4DestroyShaderVariant(Dev, &Copy->CopyVs);
        Ps4Free(Copy);
    }
}

/* The geometry shader without stream output that rasterizes what So makes, or NULL. */
static PS4_D3D11_SHADER *
Ps4GetSoRasterGs(PS4_D3D11_DEVICE *Dev, PS4_D3D11_SHADER *So)
{
    PS4_D3D11_SHADER *Raster = So->SoRasterGs;

    if (Raster == NULL)
    {
        Raster = (PS4_D3D11_SHADER *)Ps4Alloc(sizeof(*Raster));
        if (Raster == NULL)
        {
            Ps4SetError(Dev, E_OUTOFMEMORY);
            return NULL;
        }
        Raster->Stage = PS4_GCN_STAGE_GS;
        memcpy(Raster->OutputSig, So->OutputSig, sizeof(Raster->OutputSig));
        Raster->OutputSigCount = So->OutputSigCount;
        Raster->LinkageSignature = So->LinkageSignature;
        So->SoRasterGs = Raster;
        if (FAILED(Ps4BuildGeometryPrograms(Dev, Raster, So, So->SoRasterizedStream)))
            OutputDebugStringA("ps4d3d11: GS with stream output cannot rasterize\n");
    }
    if (!Raster->IsSupportedStage)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return NULL;
    }
    return Raster;
}

static VOID
Ps4CreateGeometryShaderCommon(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
    HRESULT Hr;

    (VOID)hRTShader;
    if (Dev == NULL || Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Ps4InitShaderBytecode(
        Dev, Shader, PS4_GCN_STAGE_GS,
        pCode, pSignatures, pSignatures11_1);
    if (Shader->CodeCopy == NULL)
        return;
    Hr = Ps4BuildGeometryPrograms(Dev, Shader, Shader, 0U);
    if (FAILED(Hr))
        Ps4SetError(Dev, Hr);
}

static VOID APIENTRY
Ps4CreateGeometryShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    Ps4CreateGeometryShaderCommon(
        hDevice, pCode, hShader, hRTShader,
        pSignatures, NULL);
}

static VOID
Ps4CreateGeometryShaderWithStreamOutputCommon(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pCreateGS,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
    PS4_GCN_SO_ENTRY Entries[PS4_GCN_SO_MAX_ENTRIES];
    PS4_GCN_SO_DECL Decl;
    PS4_GCN_PROGRAM GsProg, CopyVsProg;
    HRESULT Hr;
    UINT i;

    (VOID)hRTShader;
    if (Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    ZeroMemory(Shader, sizeof(*Shader));
    if (!Dev || !Dev->HasPrivateSo)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    /* Without entries it is a geometry shader like any other. */
    if (pCreateGS && !pCreateGS->NumEntries && pCreateGS->pShaderCode && !pCreateGS->RasterizedStream)
    {
        Ps4CreateGeometryShaderCommon(hDevice, pCreateGS->pShaderCode, hShader, hRTShader,
                                      pSignatures, pSignatures11_1);
        return;
    }
    if (!pCreateGS ||
        !pCreateGS->pOutputStreamDecl || !pCreateGS->NumEntries ||
        pCreateGS->NumEntries > ARRAYSIZE(Entries) ||
        !pCreateGS->NumStrides || pCreateGS->NumStrides > PS4_GCN_SO_SLOTS ||
        !pCreateGS->BufferStridesInBytes)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (pCreateGS->RasterizedStream > 3U && pCreateGS->RasterizedStream != UINT_MAX)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    for (i = 0; i < pCreateGS->NumEntries; ++i)
    {
        const D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY *Entry = &pCreateGS->pOutputStreamDecl[i];
        Entries[i].Stream = Entry->Stream;
        Entries[i].OutputSlot = Entry->OutputSlot;
        Entries[i].Register = Entry->RegisterIndex;
        Entries[i].RegisterMask = Entry->RegisterMask;
    }
    if (Ps4GcnBuildSoDecl(Entries, pCreateGS->NumEntries, pCreateGS->BufferStridesInBytes,
                          pCreateGS->NumStrides, &Decl))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Dev->HasPrivateSoSlots)
    {
        for (i = 1; i < PS4_GCN_SO_SLOTS; ++i)
            if (Decl.FootprintDwords[i])
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
    }
    if (pCreateGS->pShaderCode != NULL)
    {
        Ps4InitShaderBytecode(
            Dev, Shader, PS4_GCN_STAGE_GS,
            pCreateGS->pShaderCode,
            pSignatures, pSignatures11_1);
        if (Shader->CodeCopy == NULL)
            return;
        ZeroMemory(&GsProg, sizeof(GsProg));
        ZeroMemory(&CopyVsProg, sizeof(CopyVsProg));
        if (Ps4GcnCompileDxbcGsStreamOutput(Shader->CodeCopy, Shader->CodeDwords,
                                            Entries, pCreateGS->NumEntries,
                                            pCreateGS->BufferStridesInBytes, pCreateGS->NumStrides,
                                            pCreateGS->RasterizedStream,
                                            &Shader->PointGsLayout, &GsProg, &CopyVsProg) != 0 ||
            !Ps4SrvSlotsSupported(Dev, &GsProg))
        {
            Ps4DumpFailedDxbc(Shader, 0, &GsProg);
            Ps4GcnFreeProgram(&GsProg);
            Ps4GcnFreeProgram(&CopyVsProg);
            Shader->IsSupportedStage = FALSE;
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Hr = Ps4InstallShaderProgram(Dev, &GsProg, NULL, 0, 0, 0, FALSE, NULL,
                                     &Shader->DefaultVariant);
        if (SUCCEEDED(Hr))
            Hr = Ps4InstallShaderProgram(Dev, &CopyVsProg, NULL, 0, 0, 0, FALSE, NULL,
                                         &Shader->GsCopyVsVariant);
        if (FAILED(Hr))
        {
            Ps4DestroyShaderVariant(Dev, &Shader->DefaultVariant);
            Ps4DestroyShaderVariant(Dev, &Shader->GsCopyVsVariant);
            Shader->IsSupportedStage = FALSE;
            Ps4SetError(Dev, Hr);
            Ps4GcnFreeProgram(&GsProg);
            Ps4GcnFreeProgram(&CopyVsProg);
            return;
        }
        Shader->IsSoGeometry = TRUE;
        Shader->IsSupportedStage = TRUE;
        (VOID)Ps4GcnReadAdvancedStageInfo(Shader->CodeCopy, Shader->CodeDwords,
                                          &Shader->AdvancedInfo);
        Ps4GcnFreeProgram(&GsProg);
        Ps4GcnFreeProgram(&CopyVsProg);
    }

    Shader->SoEntries = Ps4Alloc(pCreateGS->NumEntries * sizeof(*Entries));
    if (!Shader->SoEntries)
    {
        Ps4DestroyShaderVariant(Dev, &Shader->DefaultVariant);
        Ps4DestroyShaderVariant(Dev, &Shader->GsCopyVsVariant);
        Ps4SetError(Dev, E_OUTOFMEMORY);
        return;
    }
    Shader->SoEntryCount = pCreateGS->NumEntries;
    for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
        Shader->SoStrideBytes[i] = Decl.StrideBytes[i];
    memcpy(Shader->SoEntries, Entries, Shader->SoEntryCount * sizeof(*Entries));
    Shader->SoRasterizedStream = pCreateGS->RasterizedStream;
}

static VOID APIENTRY
Ps4CreateGeometryShaderWithStreamOutput(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pCreateGS,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    Ps4CreateGeometryShaderWithStreamOutputCommon(
        hDevice, pCreateGS, hShader, hRTShader,
        pSignatures, NULL);
}

static VOID APIENTRY
Ps4GsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    if (Dev != NULL && Dev->Gs != hShader.pDrvPrivate)
    {
        Dev->Gs = hShader.pDrvPrivate;
        Dev->SoVariantVs = NULL;
    }
}

/* The programs depend on each other, so the first draw compiles them. */
static VOID
Ps4CreateTessShaderCommon(
    D3D10DDI_HDEVICE hDevice,
    PS4_GCN_STAGE Stage,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *pSignatures11_1)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;

    if (Dev == NULL || Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Ps4InitShaderBytecode(Dev, Shader, Stage, pCode, pSignatures, pSignatures11_1);
    if (Shader->CodeCopy == NULL)
        return;
    Shader->IsSupportedStage =
        Ps4GcnReadAdvancedStageInfo(Shader->CodeCopy, Shader->CodeDwords,
                                    &Shader->AdvancedInfo) == 0 &&
        Shader->AdvancedInfo.ShaderType == (Stage == PS4_GCN_STAGE_HS ? 3U : 4U);
    if (Shader->InterfaceCount != 0U)
        Ps4LogShaderError(Shader, "no class linkage in this stage");
    if (!Shader->IsSupportedStage || Shader->InterfaceCount != 0U)
        Ps4SetError(Dev, E_NOTIMPL);
}

static VOID
Ps4CreateTessShader(
    D3D10DDI_HDEVICE hDevice,
    PS4_GCN_STAGE Stage,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *pSignatures)
{
    D3D10DDIARG_STAGE_IO_SIGNATURES Io;

    ZeroMemory(&Io, sizeof(Io));
    if (pSignatures != NULL)
    {
        Io.pInputSignature = pSignatures->pInputSignature;
        Io.NumInputSignatureEntries = pSignatures->NumInputSignatureEntries;
        Io.pOutputSignature = pSignatures->pOutputSignature;
        Io.NumOutputSignatureEntries = pSignatures->NumOutputSignatureEntries;
    }
    Ps4CreateTessShaderCommon(hDevice, Stage, pCode, hShader, &Io, NULL);
}

static VOID APIENTRY
Ps4CreateHullShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *pSignatures)
{
    (VOID)hRTShader;
    Ps4CreateTessShader(hDevice, PS4_GCN_STAGE_HS, pCode, hShader, pSignatures);
}

static VOID APIENTRY
Ps4CreateDomainShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D11DDIARG_TESSELLATION_IO_SIGNATURES *pSignatures)
{
    (VOID)hRTShader;
    Ps4CreateTessShader(hDevice, PS4_GCN_STAGE_DS, pCode, hShader, pSignatures);
}

static VOID APIENTRY
Ps4CreateComputeShader(
    D3D10DDI_HDEVICE hDevice,
    const UINT *pCode,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
    HRESULT Hr;

    (VOID)hRTShader;
    if (Dev == NULL || Shader == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Ps4InitShaderBytecode(
        Dev, Shader, PS4_GCN_STAGE_CS,
        pCode, NULL, NULL);
    if (Shader->CodeCopy == NULL)
        return;

    if (Shader->InterfaceCount == 0U)
    {
        Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0, 0, FALSE, NULL, &Shader->DefaultVariant);
        if (FAILED(Hr))
            Ps4SetError(Dev, Hr);
    }
}

static VOID APIENTRY
Ps4DestroyShader(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SHADER *Shader = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Shader == NULL)
        return;

    if (Dev->Vs == Shader) Dev->Vs = NULL;
    if (Dev->Hs == Shader) Dev->Hs = NULL;
    if (Dev->Ds == Shader) Dev->Ds = NULL;
    if (Dev->Gs == Shader) Dev->Gs = NULL;
    if (Dev->Ps == Shader) Dev->Ps = NULL;
    if (Dev->Cs == Shader) Dev->Cs = NULL;
    if (Dev->SoVariantVs == Shader || Shader->SoEntries)
        Dev->SoVariantVs = NULL;
    Ps4Free(Shader->SoEntries);
    if (Shader->SoRasterGs != NULL)
    {
        Ps4DestroyShaderVariant(Dev, &Shader->SoRasterGs->DefaultVariant);
        Ps4DestroyShaderVariant(Dev, &Shader->SoRasterGs->GsCopyVsVariant);
        Ps4DestroyLayerCopies(Dev, Shader->SoRasterGs);
        Ps4Free(Shader->SoRasterGs);
    }
    Ps4DestroyLayerCopies(Dev, Shader);

    Ps4DestroyShaderVariant(Dev, &Shader->DefaultVariant);
    Ps4DestroyShaderVariant(Dev, &Shader->PackedMrt0Variant);
    Ps4DestroyShaderVariant(Dev, &Shader->DualSourceVariant);
    Ps4DestroyShaderVariant(Dev, &Shader->PackedDualSourceVariant);
    Ps4DestroyShaderVariant(Dev, &Shader->GsCopyVsVariant);
    for (i = 0; i < PS4_D3D11_VS_CACHE_SIZE; ++i)
        Ps4DestroyShaderVariant(Dev, &Shader->Variants[i]);

    Ps4Free(Shader->CodeCopy);
    Shader->CodeCopy = NULL;
    Shader->CodeDwords = 0;
}

static SIZE_T APIENTRY
Ps4CalcPrivateBlendStateSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_1_DDI_BLEND_DESC *pBlendDesc)
{
    (VOID)hDevice;
    (VOID)pBlendDesc;
    return sizeof(PS4_D3D11_BLEND_STATE);
}

static VOID APIENTRY
Ps4CreateBlendState(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_1_DDI_BLEND_DESC *pBlendDesc,
    D3D10DDI_HBLENDSTATE hBlendState,
    D3D10DDI_HRTBLENDSTATE hRTBlendState)
{
    PS4_D3D11_BLEND_STATE *Bs = (PS4_D3D11_BLEND_STATE *)hBlendState.pDrvPrivate;
    UINT i;
    (VOID)hDevice;
    (VOID)hRTBlendState;

    if (Bs == NULL || pBlendDesc == NULL)
        return;

    Bs->AlphaToCoverage = pBlendDesc->AlphaToCoverageEnable;
    for (i = 0; i < PS4_D3D11_MAX_RTVS; ++i)
    {
        const D3D10_DDI_RENDER_TARGET_BLEND_DESC1 *Src =
            &pBlendDesc->RenderTarget[pBlendDesc->IndependentBlendEnable ? i : 0];
        PS4_D3D11_BLEND_TARGET *Target = &Bs->Targets[i];

        Target->BlendEnable = Src->BlendEnable ? TRUE : FALSE;
        Target->Blend.SrcBlend = Ps4TranslateBlendFactor(Src->SrcBlend);
        Target->Blend.DestBlend = Ps4TranslateBlendFactor(Src->DestBlend);
        Target->Blend.BlendOp = Ps4TranslateBlendOp(Src->BlendOp);
        Target->Blend.SrcBlendAlpha = Ps4TranslateBlendFactor(Src->SrcBlendAlpha);
        Target->Blend.DestBlendAlpha = Ps4TranslateBlendFactor(Src->DestBlendAlpha);
        Target->Blend.BlendOpAlpha = Ps4TranslateBlendOp(Src->BlendOpAlpha);
        Target->ColorWriteMask = Src->RenderTargetWriteMask & 0x0FU;
    }
}

static VOID APIENTRY
Ps4DestroyBlendState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HBLENDSTATE hBlendState)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_BLEND_STATE *Bs = (PS4_D3D11_BLEND_STATE *)hBlendState.pDrvPrivate;

    if (Dev != NULL && Dev->BlendState == Bs)
        Dev->BlendState = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateDepthStencilStateSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_DEPTH_STENCIL_DESC *pDepthStencilDesc)
{
    (VOID)hDevice;
    (VOID)pDepthStencilDesc;
    return sizeof(PS4_D3D11_DEPTH_STENCIL_STATE);
}

static PS4_3D_STENCIL_FACE
Ps4TranslateStencilFace(const D3D10_DDI_DEPTH_STENCILOP_DESC *Face)
{
    PS4_3D_STENCIL_FACE Out;
    Out.Func = Ps4TranslateComparison(Face->StencilFunc);
    Out.FailOp = Ps4TranslateStencilOp(Face->StencilFailOp);
    Out.DepthFailOp = Ps4TranslateStencilOp(Face->StencilDepthFailOp);
    Out.PassOp = Ps4TranslateStencilOp(Face->StencilPassOp);
    return Out;
}

static VOID APIENTRY
Ps4CreateDepthStencilState(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_DEPTH_STENCIL_DESC *pDesc,
    D3D10DDI_HDEPTHSTENCILSTATE hDepthStencilState,
    D3D10DDI_HRTDEPTHSTENCILSTATE hRTDepthStencilState)
{
    PS4_D3D11_DEPTH_STENCIL_STATE *Ds =
        (PS4_D3D11_DEPTH_STENCIL_STATE *)hDepthStencilState.pDrvPrivate;
    (VOID)hDevice;
    (VOID)hRTDepthStencilState;

    if (Ds == NULL || pDesc == NULL)
        return;

    Ds->DepthEnable = pDesc->DepthEnable ? TRUE : FALSE;
    Ds->DepthWrite = (pDesc->DepthWriteMask != D3D10_DDI_DEPTH_WRITE_MASK_ZERO) ? TRUE : FALSE;
    Ds->DepthFunc = Ps4TranslateComparison(pDesc->DepthFunc);
    Ds->StencilEnable = pDesc->StencilEnable ? TRUE : FALSE;
    Ds->StencilReadMask = pDesc->StencilReadMask;
    Ds->StencilWriteMask = pDesc->StencilWriteMask;
    Ds->FrontStencil = Ps4TranslateStencilFace(&pDesc->FrontFace);
    Ds->BackStencil = Ps4TranslateStencilFace(&pDesc->BackFace);
}

static VOID APIENTRY
Ps4DestroyDepthStencilState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HDEPTHSTENCILSTATE hDepthStencilState)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_DEPTH_STENCIL_STATE *Ds =
        (PS4_D3D11_DEPTH_STENCIL_STATE *)hDepthStencilState.pDrvPrivate;

    if (Dev != NULL && Dev->DepthStencilState == Ds)
        Dev->DepthStencilState = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateRasterizerStateSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_RASTERIZER_DESC *pRasterizerDesc)
{
    (VOID)hDevice;
    (VOID)pRasterizerDesc;
    return sizeof(PS4_D3D11_RASTERIZER_STATE);
}

static VOID APIENTRY
Ps4CreateRasterizerState(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_RASTERIZER_DESC *pDesc,
    D3D10DDI_HRASTERIZERSTATE hRasterizerState,
    D3D10DDI_HRTRASTERIZERSTATE hRTRasterizerState)
{
    PS4_D3D11_RASTERIZER_STATE *Rs =
        (PS4_D3D11_RASTERIZER_STATE *)hRasterizerState.pDrvPrivate;
    (VOID)hDevice;
    (VOID)hRTRasterizerState;

    if (Rs == NULL || pDesc == NULL)
        return;

    Rs->Wireframe = (pDesc->FillMode == D3D10_DDI_FILL_WIREFRAME) ? TRUE : FALSE;
    Rs->CullMode = Ps4TranslateCullMode(pDesc->CullMode);
    Rs->FrontCounterClockwise = pDesc->FrontCounterClockwise ? TRUE : FALSE;
    Rs->DepthClipEnable = pDesc->DepthClipEnable ? TRUE : FALSE;
    Rs->ScissorEnable = pDesc->ScissorEnable ? TRUE : FALSE;
    Rs->DepthBias = pDesc->DepthBias;
    Rs->SlopeScaledDepthBias = pDesc->SlopeScaledDepthBias;
    Rs->DepthBiasClamp = pDesc->DepthBiasClamp;
}

static VOID APIENTRY
Ps4DestroyRasterizerState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRASTERIZERSTATE hRasterizerState)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RASTERIZER_STATE *Rs =
        (PS4_D3D11_RASTERIZER_STATE *)hRasterizerState.pDrvPrivate;

    if (Dev != NULL && Dev->RasterizerState == Rs)
        Dev->RasterizerState = NULL;
}

static SIZE_T APIENTRY
Ps4CalcPrivateSamplerSize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_SAMPLER_DESC *pSamplerDesc)
{
    (VOID)hDevice;
    (VOID)pSamplerDesc;
    return sizeof(PS4_D3D11_SAMPLER_STATE);
}

static VOID APIENTRY
Ps4CreateSampler(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_SAMPLER_DESC *pDesc,
    D3D10DDI_HSAMPLER hSampler,
    D3D10DDI_HRTSAMPLER hRTSampler)
{
    PS4_D3D11_SAMPLER_STATE *Samp = (PS4_D3D11_SAMPLER_STATE *)hSampler.pDrvPrivate;
    ULONG Flags = 0;

    (VOID)hDevice;
    (VOID)hRTSampler;
    if (Samp == NULL || pDesc == NULL)
        return;

    ZeroMemory(Samp, sizeof(*Samp));
    if (D3D10_DDI_DECODE_MIN_FILTER(pDesc->Filter) == D3D10_DDI_FILTER_TYPE_LINEAR)
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MIN;
    if (D3D10_DDI_DECODE_MAG_FILTER(pDesc->Filter) == D3D10_DDI_FILTER_TYPE_LINEAR)
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MAG;
    if (D3D10_DDI_DECODE_MIP_FILTER(pDesc->Filter) == D3D10_DDI_FILTER_TYPE_LINEAR)
        Flags |= PS4_3D_SAMP_FILTER_LINEAR_MIP;
    if (D3D10_DDI_DECODE_IS_COMPARISON_FILTER(pDesc->Filter))
        Flags |= PS4_3D_SAMP_COMPARISON;
    if (D3D10_DDI_DECODE_IS_ANISOTROPIC_FILTER(pDesc->Filter) && pDesc->MaxAnisotropy > 1U)
    {
        ULONG MaxMinusOne = PS4_3D_SAMP_ANISO_MASK >> PS4_3D_SAMP_ANISO_SHIFT;
        ULONG Requested = pDesc->MaxAnisotropy - 1U;
        Flags |= (Requested < MaxMinusOne ? Requested : MaxMinusOne) << PS4_3D_SAMP_ANISO_SHIFT;
    }

    Samp->Desc.Flags = Flags;
    Samp->Desc.AddressU = Ps4TranslateAddressMode(pDesc->AddressU);
    Samp->Desc.AddressV = Ps4TranslateAddressMode(pDesc->AddressV);
    Samp->Desc.AddressW = Ps4TranslateAddressMode(pDesc->AddressW);
    memcpy(Samp->Desc.BorderColor, pDesc->BorderColor, sizeof(Samp->Desc.BorderColor));
    Samp->Desc.MipLodBias = pDesc->MipLODBias;
    Samp->Desc.MinLod = pDesc->MinLOD;
    Samp->Desc.MaxLod = pDesc->MaxLOD;
    Samp->Desc.ComparisonFunc = Ps4TranslateComparison(pDesc->ComparisonFunc);
}

static VOID APIENTRY
Ps4DestroySampler(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSAMPLER hSampler)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_SAMPLER_STATE *Samp = (PS4_D3D11_SAMPLER_STATE *)hSampler.pDrvPrivate;
    UINT i;

    if (Dev == NULL || Samp == NULL)
        return;

    for (i = 0; i < PS4_D3D11_MAX_SAMPLERS; ++i)
    {
        if (Dev->VsSamplers[i] == Samp) Dev->VsSamplers[i] = NULL;
        if (Dev->GsSamplers[i] == Samp) Dev->GsSamplers[i] = NULL;
        if (Dev->HsSamplers[i] == Samp) Dev->HsSamplers[i] = NULL;
        if (Dev->DsSamplers[i] == Samp) Dev->DsSamplers[i] = NULL;
        if (Dev->PsSamplers[i] == Samp) Dev->PsSamplers[i] = NULL;
        if (Dev->CsSamplers[i] == Samp) Dev->CsSamplers[i] = NULL;
    }
}

/* ============================================================================
 * State Binding Entry Points
 * ============================================================================ */

static VOID APIENTRY
Ps4VsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_CBS)
        {
            Dev->VsConstantBuffers[Slot] = phBuffers ? (PS4_D3D11_RESOURCE *)phBuffers[i].pDrvPrivate : NULL;
            Dev->VsConstantFirst[Slot] = 0;
            Dev->VsConstantCount[Slot] = UINT_MAX;
        }
    }
}

static VOID APIENTRY
Ps4PsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_CBS)
        {
            Dev->PsConstantBuffers[Slot] = phBuffers ? (PS4_D3D11_RESOURCE *)phBuffers[i].pDrvPrivate : NULL;
            Dev->PsConstantFirst[Slot] = 0;
            Dev->PsConstantCount[Slot] = UINT_MAX;
        }
    }
}

static VOID
Ps4SetShaderResources(
    PS4_D3D11_SRV **Bindings,
    UINT StartSlot,
    UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    UINT i;

    for (i = 0; i < NumViews; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_SRVS)
            Bindings[Slot] = phViews ? (PS4_D3D11_SRV *)phViews[i].pDrvPrivate : NULL;
    }
}

static VOID
Ps4SetConstantBuffers(
    PS4_D3D11_RESOURCE **Bindings,
    UINT *FirstConstants,
    UINT *NumConstants,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    UINT i;

    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_CBS)
        {
            Bindings[Slot] = phBuffers ? (PS4_D3D11_RESOURCE *)phBuffers[i].pDrvPrivate : NULL;
            FirstConstants[Slot] = 0;
            NumConstants[Slot] = UINT_MAX;
        }
    }
}

static BOOL
Ps4ResolveConstantBufferRange(
    _In_ const PS4_D3D11_RESOURCE *Resource,
    _In_ UINT FirstConstant,
    _In_ UINT NumConstants,
    _Out_ PUINT AllocationOffset,
    _Out_ PUINT ByteSize)
{
    ULONGLONG Offset;
    ULONGLONG Size;

    *AllocationOffset = 0;
    *ByteSize = 0;
    if (Resource == NULL || Resource->hAllocation == 0)
        return FALSE;
    if (NumConstants == UINT_MAX)
    {
        *ByteSize = Resource->ByteSize;
        return *ByteSize != 0;
    }
    if (NumConstants == 0 ||
        FirstConstant > MAXUINT / 16U ||
        NumConstants > MAXUINT / 16U)
    {
        return FALSE;
    }
    Offset = (ULONGLONG)FirstConstant * 16ULL;
    Size = (ULONGLONG)NumConstants * 16ULL;
    if (Offset >= Resource->ByteSize ||
        Size > (ULONGLONG)Resource->ByteSize - Offset)
    {
        return FALSE;
    }
    *AllocationOffset = (UINT)Offset;
    *ByteSize = (UINT)Size;
    return TRUE;
}

static VOID
Ps4SetSamplers(
    PS4_D3D11_SAMPLER_STATE **Bindings,
    UINT StartSlot,
    UINT NumSamplers,
    const D3D10DDI_HSAMPLER *phSamplers)
{
    UINT i;

    for (i = 0; i < NumSamplers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_SAMPLERS)
            Bindings[Slot] = phSamplers ? (PS4_D3D11_SAMPLER_STATE *)phSamplers[i].pDrvPrivate : NULL;
    }
}

static VOID APIENTRY
Ps4VsSetShaderResources(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumViews,
                        const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetShaderResources(Dev->VsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4PsSetShaderResources(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumViews,
                        const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetShaderResources(Dev->PsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4VsSetSamplers(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumSamplers,
                 const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetSamplers(Dev->VsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4PsSetSamplers(D3D10DDI_HDEVICE hDevice, UINT StartSlot, UINT NumSamplers,
                 const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetSamplers(Dev->PsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4GsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetConstantBuffers(
            Dev->GsConstantBuffers, Dev->GsConstantFirst,
            Dev->GsConstantCount, StartSlot, NumBuffers, phBuffers);
}

static VOID APIENTRY
Ps4GsSetShaderResources(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetShaderResources(Dev->GsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4GsSetSamplers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumSamplers,
    const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetSamplers(Dev->GsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4HsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetConstantBuffers(
            Dev->HsConstantBuffers, Dev->HsConstantFirst,
            Dev->HsConstantCount, StartSlot, NumBuffers, phBuffers);
}

static VOID APIENTRY
Ps4HsSetShaderResources(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetShaderResources(Dev->HsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4HsSetSamplers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumSamplers,
    const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetSamplers(Dev->HsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4DsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetConstantBuffers(
            Dev->DsConstantBuffers, Dev->DsConstantFirst,
            Dev->DsConstantCount, StartSlot, NumBuffers, phBuffers);
}

static VOID APIENTRY
Ps4DsSetShaderResources(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetShaderResources(Dev->DsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4DsSetSamplers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumSamplers,
    const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Ps4SetSamplers(Dev->DsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4VsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Vs = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
}

static VOID APIENTRY
Ps4PsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Ps = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
}

static VOID APIENTRY
Ps4HsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Hs = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
}

static VOID APIENTRY
Ps4DsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Ds = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
}

static HRESULT
Ps4BindShaderInterfaces(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *Shader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    /* The SDK leaves this type incomplete. From bit 0: uCBOffset : 12 in vectors, uCBID : 4,
     * uBaseSamp : 4, uBaseTex : 7, uReserved : 5. The compiler takes them apart. */
    const UINT *PointerData = (const UINT *)pPointerData;
    HRESULT Hr = S_OK;
    SIZE_T Bytes;
    UINT i;

    if (Shader == NULL || Shader->InterfaceCount == 0U)
        return NumClassInstances == 0U ? S_OK : E_INVALIDARG;
    if (NumClassInstances != Shader->InterfaceCount ||
        pIfaces == NULL || pPointerData == NULL)
        return E_INVALIDARG;
    Bytes = NumClassInstances * sizeof(UINT);
    if (Shader->InterfacesBound &&
        memcmp(Shader->InterfaceTableIds, pIfaces, Bytes) == 0 &&
        memcmp(Shader->InterfacePointerData, PointerData, Bytes) == 0)
        return S_OK;

    Shader->InterfacesBound = FALSE;
    Ps4DestroyShaderVariant(Dev, &Shader->DefaultVariant);
    Ps4DestroyShaderVariant(Dev, &Shader->PackedMrt0Variant);
    Ps4DestroyShaderVariant(Dev, &Shader->DualSourceVariant);
    Ps4DestroyShaderVariant(Dev, &Shader->PackedDualSourceVariant);
    for (i = 0; i < PS4_D3D11_VS_CACHE_SIZE; ++i)
        Ps4DestroyShaderVariant(Dev, &Shader->Variants[i]);

    memcpy(Shader->InterfaceTableIds, pIfaces, Bytes);
    memcpy(Shader->InterfacePointerData, PointerData, Bytes);
    Shader->InterfacesBound = TRUE;

    /* Vertex shaders with inputs compile per input layout. */
    if (Shader->Stage == PS4_GCN_STAGE_PS)
        Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0,
            PS4_GCN_COMPILE_MRT0_ONLY, FALSE, NULL, &Shader->DefaultVariant);
    else if (Shader->Stage == PS4_GCN_STAGE_CS || !Shader->HasVertexInputs)
        Hr = Ps4CompileShaderVariant(Dev, Shader, NULL, 0, 0, 0,
            FALSE, NULL, &Shader->DefaultVariant);
    Shader->InterfacesBound = SUCCEEDED(Hr);
    return Hr;
}

static VOID APIENTRY
Ps4VsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    HRESULT Hr = Ps4BindShaderInterfaces(Dev, (PS4_D3D11_SHADER *)hShader.pDrvPrivate,
                                         NumClassInstances, pIfaces, pPointerData);

    /* Also after a failure: the draws must fail then, not use the last shader. */
    Ps4VsSetShader(hDevice, hShader);
    if (FAILED(Hr))
        Ps4SetError(Dev, Hr);
}

static VOID APIENTRY
Ps4PsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    HRESULT Hr = Ps4BindShaderInterfaces(Dev, (PS4_D3D11_SHADER *)hShader.pDrvPrivate,
                                         NumClassInstances, pIfaces, pPointerData);

    /* Also after a failure: the draws must fail then, not use the last shader. */
    Ps4PsSetShader(hDevice, hShader);
    if (FAILED(Hr))
        Ps4SetError(Dev, Hr);
}

static VOID APIENTRY
Ps4GsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    if (NumClassInstances != 0U)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_NOTIMPL);
        return;
    }
    (VOID)pIfaces;
    (VOID)pPointerData;
    Ps4GsSetShader(hDevice, hShader);
}

static VOID APIENTRY
Ps4HsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    if (NumClassInstances != 0U)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_NOTIMPL);
        return;
    }
    (VOID)pIfaces;
    (VOID)pPointerData;
    Ps4HsSetShader(hDevice, hShader);
}

static VOID APIENTRY
Ps4DsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    if (NumClassInstances != 0U)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_NOTIMPL);
        return;
    }
    (VOID)pIfaces;
    (VOID)pPointerData;
    Ps4DsSetShader(hDevice, hShader);
}

static VOID APIENTRY
Ps4CsSetConstantBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_CBS)
        {
            Dev->CsConstantBuffers[Slot] = phBuffers ? (PS4_D3D11_RESOURCE *)phBuffers[i].pDrvPrivate : NULL;
            Dev->CsConstantFirst[Slot] = 0;
            Dev->CsConstantCount[Slot] = UINT_MAX;
        }
    }
}

static VOID APIENTRY
Ps4CsSetShaderResources(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumViews,
    const D3D10DDI_HSHADERRESOURCEVIEW *phViews)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev != NULL)
        Ps4SetShaderResources(Dev->CsSrvs, StartSlot, NumViews, phViews);
}

static VOID APIENTRY
Ps4CsSetSamplers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumSamplers,
    const D3D10DDI_HSAMPLER *phSamplers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev != NULL)
        Ps4SetSamplers(Dev->CsSamplers, StartSlot, NumSamplers, phSamplers);
}

static VOID APIENTRY
Ps4CsSetShader(D3D10DDI_HDEVICE hDevice, D3D10DDI_HSHADER hShader)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Cs = (PS4_D3D11_SHADER *)hShader.pDrvPrivate;
}

static VOID APIENTRY
Ps4CsSetShaderWithIfaces(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER hShader,
    UINT NumClassInstances,
    const UINT *pIfaces,
    const D3D11DDIARG_POINTERDATA *pPointerData)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    HRESULT Hr = Ps4BindShaderInterfaces(Dev, (PS4_D3D11_SHADER *)hShader.pDrvPrivate,
                                         NumClassInstances, pIfaces, pPointerData);

    /* Also after a failure: the draws must fail then, not use the last shader. */
    Ps4CsSetShader(hDevice, hShader);
    if (FAILED(Hr))
        Ps4SetError(Dev, Hr);
}

static VOID APIENTRY
Ps4CsSetUnorderedAccessViews(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumViews,
    const D3D11DDI_HUNORDEREDACCESSVIEW *phViews,
    const UINT *pUAVInitialCounts)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    if (StartSlot > PS4_D3D11_MAX_UAVS || NumViews > PS4_D3D11_MAX_UAVS - StartSlot)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    for (i = 0; i < NumViews; ++i)
    {
        PS4_D3D11_UAV *Uav = phViews ? (PS4_D3D11_UAV *)phViews[i].pDrvPrivate : NULL;
        Dev->CsUavs[StartSlot + i] = Uav;
        if (Uav != NULL && Uav->hCounterAllocation != 0 &&
            pUAVInitialCounts != NULL && pUAVInitialCounts[i] != ~0U &&
            !Ps4QueueCounterReset(Dev, Uav, pUAVInitialCounts[i]))
        {
            Ps4SetError(Dev, E_FAIL);
            return;
        }
    }
}

static VOID APIENTRY
Ps4IaSetInputLayout(D3D10DDI_HDEVICE hDevice, D3D10DDI_HELEMENTLAYOUT hLayout)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->InputLayout = (PS4_D3D11_ELEMENT_LAYOUT *)hLayout.pDrvPrivate;
}

static VOID APIENTRY
Ps4IaSetVertexBuffers(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *phBuffers,
    const UINT *pStrides,
    const UINT *pOffsets)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        if (Slot < PS4_D3D11_MAX_VBS)
        {
            Dev->VertexBuffers[Slot] = phBuffers ? (PS4_D3D11_RESOURCE *)phBuffers[i].pDrvPrivate : NULL;
            Dev->VertexStrides[Slot] = pStrides ? pStrides[i] : 0;
            Dev->VertexOffsets[Slot] = pOffsets ? pOffsets[i] : 0;
        }
    }
}

static VOID APIENTRY
Ps4IaSetIndexBuffer(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hBuffer,
    DXGI_FORMAT Format,
    UINT Offset)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
    {
        Dev->IndexBuffer = (PS4_D3D11_RESOURCE *)hBuffer.pDrvPrivate;
        Dev->IndexFormat = Format;
        Dev->IndexOffset = Offset;
    }
}

static VOID APIENTRY
Ps4IaSetTopology(D3D10DDI_HDEVICE hDevice, D3D10_DDI_PRIMITIVE_TOPOLOGY Topology)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->Topology = Topology;
}

static VOID APIENTRY
Ps4SetRenderTargets(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDI_HRENDERTARGETVIEW *phRTVs,
    UINT NumRTVs,
    UINT ClearSlots,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV,
    const D3D11DDI_HUNORDEREDACCESSVIEW *phUAVs,
    const UINT *pUAVInitialCounts,
    UINT UAVStartSlot,
    UINT NumUAVs,
    UINT UAVRangeStart,
    UINT UAVRangeSize)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT i;

    if (Dev == NULL)
        return;
    if (NumRTVs > PS4_D3D11_MAX_RTVS ||
        ClearSlots > PS4_D3D11_MAX_RTVS - NumRTVs ||
        (Dev->HasExperimentalPsUavs &&
         (UAVStartSlot > PS4_D3D11_MAX_UAVS ||
          NumUAVs > PS4_D3D11_MAX_UAVS - UAVStartSlot ||
          UAVRangeStart > PS4_D3D11_MAX_UAVS ||
          UAVRangeSize > PS4_D3D11_MAX_UAVS - UAVRangeStart)))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    for (i = 0; i < NumRTVs; ++i)
        Dev->Rtvs[i] = phRTVs ? (PS4_D3D11_RTV *)phRTVs[i].pDrvPrivate : NULL;
    for (i = NumRTVs; i < NumRTVs + ClearSlots; ++i)
        Dev->Rtvs[i] = NULL;
    Dev->NumRtvs = NumRTVs;
    Dev->Dsv = (PS4_D3D11_DSV *)hDSV.pDrvPrivate;
    if (!Dev->HasExperimentalPsUavs)
        return;
    for (i = 0; i < NumRTVs; ++i)
        Dev->PsUavs[i] = NULL;
    for (i = UAVRangeStart; i < UAVRangeStart + UAVRangeSize; ++i)
        Dev->PsUavs[i] = NULL;
    for (i = 0; i < NumUAVs; ++i)
    {
        UINT Slot = UAVStartSlot + i;
        PS4_D3D11_UAV *Uav = phUAVs ? (PS4_D3D11_UAV *)phUAVs[i].pDrvPrivate : NULL;

        if (Slot >= NumRTVs)
            Dev->PsUavs[Slot] = Uav;
        if (Uav && Uav->hCounterAllocation && pUAVInitialCounts && pUAVInitialCounts[i] != ~0U)
        {
            if (!Ps4QueueCounterReset(Dev, Uav, pUAVInitialCounts[i]))
            {
                Ps4SetError(Dev, E_FAIL);
                return;
            }
        }
    }
}

static VOID APIENTRY
Ps4SetBlendState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HBLENDSTATE hState,
    const FLOAT BlendFactor[4],
    UINT SampleMask)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev == NULL)
        return;

    Dev->BlendState = (PS4_D3D11_BLEND_STATE *)hState.pDrvPrivate;
    if (BlendFactor != NULL)
        memcpy(Dev->BlendFactor, BlendFactor, sizeof(Dev->BlendFactor));
    Dev->SampleMask = SampleMask;
}

static VOID APIENTRY
Ps4SetDepthStencilState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HDEPTHSTENCILSTATE hState,
    UINT StencilRef)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev == NULL)
        return;

    Dev->DepthStencilState = (PS4_D3D11_DEPTH_STENCIL_STATE *)hState.pDrvPrivate;
    Dev->StencilRef = StencilRef;
}

static VOID APIENTRY
Ps4SetRasterizerState(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRASTERIZERSTATE hState)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
        Dev->RasterizerState = (PS4_D3D11_RASTERIZER_STATE *)hState.pDrvPrivate;
}

static VOID APIENTRY
Ps4SetViewports(
    D3D10DDI_HDEVICE hDevice,
    UINT NumViewports,
    UINT ClearViewports,
    const D3D10_DDI_VIEWPORT *pViewports)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT Count;

    (VOID)ClearViewports;
    if (Dev == NULL)
        return;

    Count = (NumViewports <= PS4_D3D11_MAX_VIEWPORTS) ? NumViewports : PS4_D3D11_MAX_VIEWPORTS;
    if (Count > 0 && pViewports != NULL)
        memcpy(Dev->Viewports, pViewports, Count * sizeof(*pViewports));
    Dev->NumViewports = Count;
}

static VOID APIENTRY
Ps4SetScissorRects(
    D3D10DDI_HDEVICE hDevice,
    UINT NumRects,
    UINT ClearRects,
    const D3D10_DDI_RECT *pRects)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    UINT Count;

    (VOID)ClearRects;
    if (Dev == NULL)
        return;

    Count = (NumRects <= PS4_D3D11_MAX_SCISSORS) ? NumRects : PS4_D3D11_MAX_SCISSORS;
    if (Count > 0 && pRects != NULL)
        memcpy(Dev->ScissorRects, pRects, Count * sizeof(*pRects));
    Dev->NumScissors = Count;
}

static BOOL Ps4IsSoOverflowQuery(D3D10DDI_QUERY Type);
static BOOL Ps4QueryTypeSupported(const PS4_D3D11_DEVICE *Dev, D3D10DDI_QUERY Type);

static VOID APIENTRY
Ps4SetPredication(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HQUERY hQuery,
    BOOL PredicateValue)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY *Query = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;

    if (Dev == NULL)
        return;
    Dev->PredicationQuery = NULL;
    Dev->PredicateSkipQuery = NULL;
    if (Query == NULL)
        return;
    if ((Query->Type != D3D10DDI_QUERY_OCCLUSIONPREDICATE && !Ps4IsSoOverflowQuery(Query->Type)) ||
        !Ps4QueryTypeSupported(Dev, Query->Type) || Query->Active)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Dev->PredicationQuery = Query;
    Dev->PredicateValue = PredicateValue;
}

/* ============================================================================
 * Clears, Draws, and Command Emission
 * ============================================================================ */

static BOOL
Ps4ClearViewRangeValid(const PS4_D3D11_RESOURCE *Res, UINT First, UINT Count)
{
    return Res->MipLevels != 0 && First < Res->SubresourceCount && Count != 0 &&
           Count - 1 <= (Res->SubresourceCount - 1 - First) / Res->MipLevels;
}

static UINT
Ps4IntegerFormatBits(DXGI_FORMAT Format, BOOL *Signed)
{
    *Signed = FALSE;
    switch (Format)
    {
        case DXGI_FORMAT_R8_SINT:
        case DXGI_FORMAT_R8G8_SINT:
        case DXGI_FORMAT_R8G8B8A8_SINT:
            *Signed = TRUE;
            return 8U;
        case DXGI_FORMAT_R8_UINT:
        case DXGI_FORMAT_R8G8_UINT:
        case DXGI_FORMAT_R8G8B8A8_UINT:
            return 8U;
        case DXGI_FORMAT_R16_SINT:
        case DXGI_FORMAT_R16G16_SINT:
        case DXGI_FORMAT_R16G16B16A16_SINT:
            *Signed = TRUE;
            return 16U;
        case DXGI_FORMAT_R16_UINT:
        case DXGI_FORMAT_R16G16_UINT:
        case DXGI_FORMAT_R16G16B16A16_UINT:
            return 16U;
        case DXGI_FORMAT_R32_SINT:
        case DXGI_FORMAT_R32G32_SINT:
        case DXGI_FORMAT_R32G32B32A32_SINT:
            *Signed = TRUE;
            return 32U;
        case DXGI_FORMAT_R32_UINT:
        case DXGI_FORMAT_R32G32_UINT:
        case DXGI_FORMAT_R32G32B32A32_UINT:
            return 32U;
        case DXGI_FORMAT_R10G10B10A2_UINT:
            return 10U;
        default:
            return 0;
    }
}

static UINT
Ps4NarrowColorExportMode(DXGI_FORMAT Format)
{
    BOOL Signed;

    switch (Ps4IntegerFormatBits(Format, &Signed))
    {
        case 8: return Signed ? PS4_GCN_EXPORT_S8 : PS4_GCN_EXPORT_U8;
        case 10: return PS4_GCN_EXPORT_U10A2;
        case 16: return Signed ? PS4_GCN_EXPORT_S16 : PS4_GCN_EXPORT_U16;
        default: return 0;
    }
}

static BOOL Ps4EncodeClearUavUint(PS4_3D_SRV_BINDING *Binding, const UINT Values[4], ULONG OutBits[4]);
static BOOL Ps4QueueClearUav(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res,
                            const PS4_3D_SRV_BINDING *Binding, UINT Offset, const ULONG Bits[4], BOOL Float);

static VOID APIENTRY
Ps4ClearRenderTargetView(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRENDERTARGETVIEW hRTV,
    FLOAT ColorRGBA[4])
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RTV *Rtv = (PS4_D3D11_RTV *)hRTV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;
    const PS4_D3D11_SUBRESOURCE *Sub;
    UINT Slices, i, IntegerBits;
    BOOL Volume, Signed, IntegerMsaa;
    ULONG Format, ClearBits[4] = {0};
    PS4_3D_SRV_BINDING Binding = {0};

    if (Dev == NULL || Rtv == NULL || Rtv->Resource == NULL || ColorRGBA == NULL)
        return;

    Res = Rtv->Resource;
    Volume = Rtv->Dimension == D3D10DDIRESOURCE_TEXTURE3D;
    Slices = Volume ? 1U : max(1U, Rtv->ArraySize);
    if (Res->hAllocation == 0 || !Ps4ClearViewRangeValid(Res, Rtv->Subresource, Slices))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Sub = &Res->Subresources[Rtv->Subresource];
    Format = (ULONG)((Rtv->Ps4Format != PS4_3D_FMT_UNKNOWN) ? Rtv->Ps4Format : Res->Ps4Format);
    IntegerBits = Ps4IntegerFormatBits(Rtv->DxgiFormat, &Signed);
    IntegerMsaa = IntegerBits != 0 && Res->MsaaSamples != 0;

    if (IntegerMsaa &&
        !Ps4MsaaColorViewSupported(Dev, Res->DxgiFormat, Rtv->DxgiFormat))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication ||
                                 (Dev->HasGpuPredicatedClear && IntegerBits == 0 && !Res->MsaaSamples)))
        return;

    if (IntegerBits != 0 && !IntegerMsaa)
    {
        UINT Values[4];

        for (i = 0; i < 4; ++i)
            Values[i] = Ps4WddmFloatToClearInteger(ColorRGBA[i], IntegerBits == 10U && i == 3U ? 2U : IntegerBits, Signed != FALSE);
        Binding.Format = Format;
        if (!Ps4EncodeClearUavUint(&Binding, Values, ClearBits))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        Binding.Flags = PS4_3D_SRV_FLAG_SET_DIM(Rtv->Dimension == D3D10DDIRESOURCE_TEXTURE1D
                                                ? PS4_3D_SRV_DIM_1D : PS4_3D_SRV_DIM_2D);
        Binding.DepthOrArray = 1;
        Binding.MipLevels = 1;
    }
    else if (!Ps4IsPitchAlignedForCb(Sub->RowPitch,
                                (Rtv->DxgiFormat != DXGI_FORMAT_UNKNOWN)
                                    ? Ps4DxgiFormatBpp(Rtv->DxgiFormat)
                                    : Res->BytesPerPixel))
    {
        return;
    }

    /* ClearRenderTargetView always clears the full RTV and ignores scissor state */
    for (i = 0; i < (Volume ? Rtv->WSize : Slices); ++i)
    {
        PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedClear ? Ps4GetDrawPredicate(Dev) : NULL;
        UINT Bindings = Predicate ? 2U : 1U;
        PS4_WDDM_3D_CMD *Cmd;
        UINT CmdOff;
        UINT SliceOffset;

        Sub = &Res->Subresources[Rtv->Subresource + (Volume ? 0U : i * Res->MipLevels)];
        SliceOffset = Volume ? (Rtv->FirstW + i) * Sub->SlicePitch : 0U;
        if (IntegerBits != 0 && !IntegerMsaa)
        {
            Binding.Width = Sub->Width;
            Binding.Height = Sub->Height;
            Binding.PitchBytes = Sub->RowPitch;
            Binding.ByteSize = Sub->SlicePitch;
            if (!Ps4QueueClearUav(Dev, Res, &Binding, Sub->Offset + SliceOffset, ClearBits, FALSE))
                return;
            continue;
        }
        if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
            return;

        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_RTV);
        Cmd->RtvFormat = Format;
        Cmd->RtvWidth = Sub->Width;
        Cmd->RtvHeight = Sub->Height;
        Cmd->RtvPitchBytes = Sub->RowPitch;
        if (Res->MsaaSamples)
        {
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
            Cmd->RtvSampleCount = Res->MsaaSamples;
        }
        memcpy(Cmd->ClearColor, ColorRGBA, sizeof(Cmd->ClearColor));

        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress),
                        Res->hAllocation, Sub->Offset + SliceOffset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
        Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
        Ps4MarkResourceQueued(Dev, Res);
    }
}

static VOID APIENTRY
Ps4ClearDepthStencilView(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV,
    UINT Flags,
    FLOAT Depth,
    UINT8 Stencil)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_DSV *Dsv = (PS4_D3D11_DSV *)hDSV.pDrvPrivate;
    PS4_D3D11_RESOURCE *Res;
    UINT Slices, i;
    ULONG ClearFlags = 0;

    if (Dev == NULL || Dsv == NULL || Dsv->Resource == NULL)
        return;

    if (Flags & D3D10_DDI_CLEAR_DEPTH)
        ClearFlags |= PS4_3D_CLEAR_DEPTH;
    if (Flags & D3D10_DDI_CLEAR_STENCIL)
        ClearFlags |= PS4_3D_CLEAR_STENCIL;
    if (ClearFlags == 0)
        return;

    Res = Dsv->Resource;
    Slices = max(1U, Dsv->ArraySize);
    if (Res->hAllocation == 0 || !Ps4ClearViewRangeValid(Res, Dsv->Subresource, Slices))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication))
        return;

    for (i = 0; i < Slices; ++i)
    {
        PS4_D3D11_QUERY *Predicate = Dev->HasGpuPredicatedClear ? Ps4GetDrawPredicate(Dev) : NULL;
        UINT Bindings = Predicate ? 2U : 1U;
        const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[Dsv->Subresource + i * Res->MipLevels];
        PS4_WDDM_3D_CMD *Cmd;
        UINT CmdOff;
        if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
            return;

        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_DSV);

        Cmd->DsvFormat = (ULONG)((Dsv->Ps4Format != PS4_3D_FMT_UNKNOWN) ? Dsv->Ps4Format : Res->Ps4Format);
        Cmd->DsvWidth = Sub->Width;
        Cmd->DsvHeight = Sub->Height;
        Cmd->DsvPitchBytes = Sub->RowPitch;
        Cmd->DsvStencilOffset = Ps4DsvStencilOffset(Sub);
        if (Res->MsaaSamples)
        {
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
            Cmd->RtvSampleCount = Res->MsaaSamples;
        }
        Cmd->ClearDepth = Depth;
        Cmd->ClearStencil = Stencil;
        Cmd->ClearFlags = ClearFlags;
        Ps4UseHtile(Dev, Res, Cmd, Predicate == NULL && (ClearFlags & PS4_3D_CLEAR_DEPTH) != 0UL);

        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
                        Res->hAllocation, Sub->Offset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);

        Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
        Ps4MarkResourceQueued(Dev, Res);
    }
}

static BOOL
Ps4ClearRenderTargetRect(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_RTV *Rtv,
    const D3D10_DDI_RECT *Rect,
    const FLOAT Color[4])
{
    PS4_D3D11_RESOURCE *Resource;
    UINT BytesPerPixel, Slices, i;
    ULONG Format;
    BOOL Signed, IntegerMsaa;
    UINT IntegerBits;

    if (Dev == NULL || Rtv == NULL || Rtv->Resource == NULL ||
        Rect == NULL || Color == NULL ||
        Rect->left < 0 || Rect->top < 0 ||
        Rect->left > Rect->right || Rect->top > Rect->bottom)
        return FALSE;
    if (Rect->left == Rect->right || Rect->top == Rect->bottom)
        return TRUE;
    Resource = Rtv->Resource;
    if (Resource->hAllocation == 0 ||
        Rtv->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
        return FALSE;
    BytesPerPixel = Ps4DxgiFormatBpp(Rtv->DxgiFormat);
    if (BytesPerPixel == 0)
        BytesPerPixel = Resource->BytesPerPixel;
    if (BytesPerPixel == 0)
        return FALSE;
    Format = (ULONG)(Rtv->Ps4Format != PS4_3D_FMT_UNKNOWN ?
        Rtv->Ps4Format : Resource->Ps4Format);
    IntegerBits = Ps4IntegerFormatBits(Rtv->DxgiFormat, &Signed);
    IntegerMsaa = IntegerBits != 0 && Resource->MsaaSamples != 0;
    if (IntegerMsaa &&
        !Ps4MsaaColorViewSupported(Dev, Resource->DxgiFormat, Rtv->DxgiFormat))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return FALSE;
    }
    Slices = max(1U, Rtv->ArraySize);
    if (!Ps4ClearViewRangeValid(
            Resource, Rtv->Subresource, Slices))
        return FALSE;
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication ||
                                 (Dev->HasGpuPredicatedClear && IntegerBits == 0 && !Resource->MsaaSamples)))
        return TRUE;

    for (i = 0; i < Slices; ++i)
    {
        const PS4_D3D11_SUBRESOURCE *Sub =
            &Resource->Subresources[
                Rtv->Subresource + i * Resource->MipLevels];
        PS4_D3D11_QUERY *Predicate;
        UINT Bindings;
        PS4_WDDM_3D_CMD *Cmd;
        UINT CmdOffset;
        UINT64 RectOffset;

        if ((UINT)Rect->right > Sub->Width ||
            (UINT)Rect->bottom > Sub->Height ||
            ((IntegerBits == 0 || IntegerMsaa) &&
                !Ps4IsPitchAlignedForCb(
                    Sub->RowPitch, BytesPerPixel)))
            return FALSE;
        RectOffset =
            (UINT64)(UINT)Rect->top * Sub->RowPitch +
            (UINT64)(UINT)Rect->left * BytesPerPixel;

        if (IntegerBits != 0 && !IntegerMsaa)
        {
            PS4_3D_SRV_BINDING Binding = {0};
            UINT Values[4];
            ULONG Bits[4] = {0};
            UINT Lane;

            for (Lane = 0; Lane < 4; ++Lane)
                Values[Lane] = Ps4WddmFloatToClearInteger(
                    Color[Lane],
                    IntegerBits == 10 && Lane == 3 ?
                        2 : IntegerBits,
                    Signed);
            Binding.Format = Format;
            Binding.Width = (UINT)(Rect->right - Rect->left);
            Binding.Height =
                (UINT)(Rect->bottom - Rect->top);
            Binding.PitchBytes = Sub->RowPitch;
            Binding.ByteSize =
                Binding.Height * Binding.PitchBytes;
            Binding.DepthOrArray = 1;
            Binding.MipLevels = 1;
            Binding.Flags = PS4_3D_SRV_FLAG_SET_DIM(
                Rtv->Dimension ==
                    D3D10DDIRESOURCE_TEXTURE1D ?
                    PS4_3D_SRV_DIM_1D :
                    PS4_3D_SRV_DIM_2D);
            if (RectOffset > UINT_MAX ||
                RectOffset > Resource->TotalAllocBytes -
                    Sub->Offset)
                return FALSE;
            if (!Ps4EncodeClearUavUint(
                    &Binding, Values, Bits) ||
                !Ps4QueueClearUav(
                    Dev, Resource, &Binding,
                    Sub->Offset + (UINT)RectOffset,
                    Bits, FALSE))
                return FALSE;
            continue;
        }

        Predicate = Dev->HasGpuPredicatedClear ?
            Ps4GetDrawPredicate(Dev) : NULL;
        Bindings = Predicate != NULL ? 2U : 1U;
        if (!Ps4EnsureCommandSpace(
                Dev, sizeof(PS4_WDDM_3D_CMD),
                Bindings, Bindings))
            return FALSE;
        CmdOffset = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)
            (Dev->pCommandBuffer + CmdOffset);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_RTV);
        Cmd->RtvFormat = Format;
        Cmd->RtvWidth = Sub->Width;
        Cmd->RtvHeight = Sub->Height;
        Cmd->RtvPitchBytes = Sub->RowPitch;
        Cmd->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
        Cmd->ScissorLeft = Rect->left;
        Cmd->ScissorTop = Rect->top;
        Cmd->ScissorRight = Rect->right;
        Cmd->ScissorBottom = Rect->bottom;
        if (Resource->MsaaSamples != 0)
        {
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
            Cmd->RtvSampleCount = Resource->MsaaSamples;
        }
        memcpy(Cmd->ClearColor, Color, sizeof(Cmd->ClearColor));
        Ps4AddPatchAddr(
            Dev, CmdOffset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress),
            Resource->hAllocation,
            Sub->Offset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOffset);
        Dev->CommandOffset += sizeof(*Cmd);
        Ps4MarkResourceQueued(Dev, Resource);
    }
    return TRUE;
}

static BOOL
Ps4ClearDepthStencilRect(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_DSV *Dsv,
    UINT Flags,
    FLOAT Depth,
    UINT8 Stencil,
    const D3D10_DDI_RECT *Rect)
{
    PS4_D3D11_RESOURCE *Resource;
    ULONG ClearFlags = 0;
    UINT Slices, i;
    FLOAT ClearDepth = Depth;

    if (Flags & D3D10_DDI_CLEAR_DEPTH)
        ClearFlags |= PS4_3D_CLEAR_DEPTH;
    if (Flags & D3D10_DDI_CLEAR_STENCIL)
        ClearFlags |= PS4_3D_CLEAR_STENCIL;
    if (ClearFlags == 0)
        return TRUE;
    if (Dev == NULL || Dsv == NULL || Dsv->Resource == NULL ||
        Rect == NULL || Rect->left < 0 || Rect->top < 0 ||
        Rect->left > Rect->right || Rect->top > Rect->bottom)
        return FALSE;
    if (Rect->left == Rect->right || Rect->top == Rect->bottom)
        return TRUE;
    Resource = Dsv->Resource;
    if (Resource->hAllocation == 0 ||
        Dsv->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return FALSE;
    }
    Slices = max(1U, Dsv->ArraySize);
    if (!Ps4ClearViewRangeValid(
            Resource, Dsv->Subresource, Slices))
        return FALSE;
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication))
        return TRUE;
    if (!(ClearDepth == ClearDepth))
        ClearDepth = 0.0f;
    else if (ClearDepth < 0.0f)
        ClearDepth = 0.0f;
    else if (ClearDepth > 1.0f)
        ClearDepth = 1.0f;
    for (i = 0; i < Slices; ++i)
    {
        const PS4_D3D11_SUBRESOURCE *Sub =
            &Resource->Subresources[
                Dsv->Subresource + i * Resource->MipLevels];
        PS4_D3D11_QUERY *Predicate =
            Dev->HasGpuPredicatedClear ?
                Ps4GetDrawPredicate(Dev) : NULL;
        UINT Bindings = Predicate != NULL ? 2U : 1U;
        PS4_WDDM_3D_CMD *Cmd;
        UINT CmdOffset;

        if ((UINT)Rect->right > Sub->Width ||
            (UINT)Rect->bottom > Sub->Height)
            return FALSE;
        if (!Ps4EnsureCommandSpace(
                Dev, sizeof(PS4_WDDM_3D_CMD),
                Bindings, Bindings))
            return FALSE;
        CmdOffset = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)
            (Dev->pCommandBuffer + CmdOffset);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_DSV);
        Cmd->DsvFormat = (ULONG)
            (Dsv->Ps4Format != PS4_3D_FMT_UNKNOWN ?
                Dsv->Ps4Format : Resource->Ps4Format);
        Cmd->DsvWidth = Sub->Width;
        Cmd->DsvHeight = Sub->Height;
        Cmd->DsvPitchBytes = Sub->RowPitch;
        Cmd->DsvStencilOffset = Ps4DsvStencilOffset(Sub);
        Cmd->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
        Cmd->ScissorLeft = Rect->left;
        Cmd->ScissorTop = Rect->top;
        Cmd->ScissorRight = Rect->right;
        Cmd->ScissorBottom = Rect->bottom;
        if (Resource->MsaaSamples != 0)
        {
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
            Cmd->RtvSampleCount = Resource->MsaaSamples;
        }
        Cmd->ClearDepth = ClearDepth;
        Cmd->ClearStencil = Stencil;
        Cmd->ClearFlags = ClearFlags;
        Ps4UseHtile(Dev, Resource, Cmd, FALSE);
        Ps4AddPatchAddr(
            Dev, CmdOffset,
            FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
            Resource->hAllocation,
            Sub->Offset, TRUE);
        Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOffset);
        Dev->CommandOffset += sizeof(*Cmd);
        Ps4MarkResourceQueued(Dev, Resource);
    }
    return TRUE;
}

static ULONG
Ps4PackResourceMinLod(
    FLOAT ResourceMinLod,
    UINT FirstMip,
    UINT MipCount)
{
    FLOAT Relative = ResourceMinLod - (FLOAT)FirstMip;
    ULONG Encoded;

    if (!(Relative > 0.0f))
        return 0UL;
    if (Relative > (FLOAT)(MipCount - 1U))
        Encoded = PS4_3D_SRV_MIP2D_MINLOD_EMPTY;
    else
        Encoded = (ULONG)(Relative * 256.0f);
    return Encoded << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
}

/* The size of the chain up to the last level of the view, or 0. The layout of a resource never
 * changes, but its computation takes longer than the rest of a binding. */
static UINT
Ps4NativeMipsSpan(const PS4_D3D11_SRV *Srv)
{
    const PS4_D3D11_RESOURCE *Res = Srv->Resource;
    const PS4_D3D11_SUBRESOURCE *Base = &Res->Subresources[0];
    const UINT FirstLevel = Srv->Subresource % Res->MipLevels;
    const BOOL Stencil = Srv->Ps4Format == PS4_3D_FMT_S8_UINT_IN_Y;
    PS4_GFX7_MIP_DESC Desc = {0};
    ULONG Span;

    Desc.Width = Base->Width;
    Desc.Height = Base->Height;
    Desc.Depth = Base->Depth;
    Desc.Layers = Res->ArraySize;
    Desc.Levels = FirstLevel + min(Srv->MipLevels ? Srv->MipLevels : 1U, Res->MipLevels - FirstLevel);
    Desc.ElementBytes = Stencil ? 1U : Res->BytesPerPixel;
    Desc.BlockCompressed = Res->IsBlockCompressed != FALSE;
    Desc.DepthTiled = Res->NativeDepth != FALSE;
    return Ps4Gfx7MipLayout(&Desc, NULL, &Span) ? Span : 0U;
}

/* Describes a view of a native mip chain from level 0 of the resource. */
static BOOL
Ps4FillNativeMipsSrv(
    const PS4_D3D11_SRV *Srv,
    ULONG SrvDim,
    PS4_3D_SRV_BINDING *Out,
    UINT *OutAllocOff)
{
    const PS4_D3D11_RESOURCE *Res = Srv->Resource;
    const PS4_D3D11_SUBRESOURCE *Base = &Res->Subresources[0];
    const UINT FirstLevel = Srv->Subresource % Res->MipLevels;
    const UINT FirstSlice = Srv->Subresource / Res->MipLevels;
    const UINT Levels = min(Srv->MipLevels ? Srv->MipLevels : 1U, Res->MipLevels - FirstLevel);
    const BOOL Stencil = Srv->Ps4Format == PS4_3D_FMT_S8_UINT_IN_Y;
    const UINT Offset = Stencil ? Base->StencilOffset : Base->Offset;
    const UINT Span = Srv->NativeSpan != 0U ? Srv->NativeSpan : Ps4NativeMipsSpan(Srv);

    if (Srv->Ps4Format == PS4_3D_FMT_UNKNOWN || Span == 0U ||
        Span > Res->TotalAllocBytes || (UINT64)Offset + Span > Res->TotalAllocBytes)
        return FALSE;

    Out->Format = (ULONG)Srv->Ps4Format;
    Out->Width = Base->Width;
    Out->Height = Base->Height;
    Out->DepthOrArray = SrvDim == PS4_3D_SRV_DIM_3D ? Base->Depth : max(1U, Srv->ArraySize);
    Out->MipLevels = Levels;
    Out->PitchBytes = PS4_3D_SRV_NATIVE_SLICES(FirstSlice, Res->ArraySize);
    Out->ByteSize = Span;
    Out->Flags = PS4_3D_SRV_FLAG_SET_DIM(SrvDim) | PS4_3D_SRV_FLAG_NATIVE_MIPS |
                 (FirstLevel << PS4_3D_SRV_MIP2D_FIRST_SHIFT);
    if (Res->NativeDepth)
        Out->Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    *OutAllocOff = Offset;
    return TRUE;
}

static BOOL
Ps4FillSrvBinding(
    const PS4_D3D11_SRV *Srv,
    PS4_3D_SRV_BINDING *Out,
    UINT *OutAllocOff,
    BOOL HasHardwareResourceMinLod)
{
    const PS4_D3D11_RESOURCE *Res;

    if (Srv == NULL || Srv->Resource == NULL || Srv->Resource->hAllocation == 0)
        return FALSE;
    Res = Srv->Resource;

    if (Srv->IsBuffer)
    {
        UINT Stride = Srv->ElementStride ? Srv->ElementStride : 4U;
        UINT64 Off64 = (UINT64)Srv->FirstElement * (UINT64)Stride;
        UINT64 Size64;
        UINT AllocOff;
        UINT ByteSize;
        BOOL IsTyped;

        if (Off64 >= (UINT64)Res->TotalAllocBytes)
            return FALSE;
        AllocOff = (UINT)Off64;
        Size64 = (UINT64)Srv->NumElements * (UINT64)Stride;
        if (Size64 == 0ULL || Size64 > (UINT64)(Res->ByteSize > AllocOff ? (Res->ByteSize - AllocOff) : 0U))
            ByteSize = (Res->ByteSize > AllocOff) ? (Res->ByteSize - AllocOff) : 0U;
        else
            ByteSize = (UINT)Size64;

        IsTyped = (!Srv->IsRawBuffer && !Srv->IsStructuredBuffer &&
                   Srv->DxgiFormat != DXGI_FORMAT_UNKNOWN);

        Out->Format = (ULONG)Srv->Ps4Format;
        Out->Width = Srv->NumElements;
        Out->Height = 1UL;
        Out->PitchBytes = Stride;
        Out->ByteSize = ByteSize;
        Out->Flags = PS4_3D_SRV_FLAG_BUFFER | (IsTyped ? PS4_3D_SRV_FLAG_TYPED_BUFFER : 0UL);
        Out->DepthOrArray = 1UL;
        Out->MipLevels = 1UL;
        *OutAllocOff = AllocOff;
        return TRUE;
    }
    else
    {
        const PS4_D3D11_SUBRESOURCE *Sub;
        ULONG SrvDim = PS4_3D_SRV_DIM_2D;
        UINT DepthOrArray = 1U;
        UINT AllocOff;
        UINT Pitch;
        UINT64 TotalSpan, SpanEnd;

        if (Srv->Subresource >= Res->SubresourceCount)
            return FALSE;
        Sub = &Res->Subresources[Srv->Subresource];
        AllocOff = Sub->Offset;
        if (AllocOff >= Res->TotalAllocBytes)
            return FALSE;
        if (Res->MsaaSamples)
        {
            Out->Format = Srv->Ps4Format;
            Out->Width = Sub->Width;
            Out->Height = Sub->Height;
            Out->PitchBytes = Srv->Ps4Format == PS4_3D_FMT_MSAA_D32S8_S ? Sub->RowPitch / 4U : Sub->RowPitch;
            Out->ByteSize = Sub->SlicePitch;
            Out->Flags = (Res->MsaaSamples == 4U ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT;
            if (Res->MsaaCenter)
                Out->Flags |= PS4_3D_SRV_MSAA_CENTER;
            Out->DepthOrArray = Out->MipLevels = 1U;
            if (Res->ArraySize > 1U)
            {
                if (!Srv->ArraySize || Sub->SlicePitch > (Res->TotalAllocBytes - AllocOff) / Srv->ArraySize)
                    return FALSE;
                Out->ByteSize = Sub->SlicePitch * Srv->ArraySize;
                Out->DepthOrArray = Srv->ArraySize;
                Out->Flags |= PS4_3D_SRV_MSAA_ARRAY;
            }
            *OutAllocOff = AllocOff;
            return TRUE;
        }

        switch (Srv->Dimension)
        {
            case D3D10DDIRESOURCE_TEXTURE1D:
                if (Res->ArraySize > 1U || Srv->ArraySize > 1U)
                {
                    SrvDim = PS4_3D_SRV_DIM_1D_ARRAY;
                    DepthOrArray = Srv->ArraySize ? Srv->ArraySize : 1U;
                }
                else
                {
                    SrvDim = PS4_3D_SRV_DIM_1D;
                    DepthOrArray = 1U;
                }
                break;

            case D3D10DDIRESOURCE_TEXTURE3D:
                SrvDim = PS4_3D_SRV_DIM_3D;
                DepthOrArray = Sub->Depth ? Sub->Depth : 1U;
                break;

            case D3D10DDIRESOURCE_TEXTURECUBE:
                SrvDim = PS4_3D_SRV_DIM_CUBE;
                DepthOrArray = (Srv->ArraySize >= 6U) ? Srv->ArraySize : 6U;
                break;

            case D3D10DDIRESOURCE_TEXTURE2D:
            default:
                if (Res->ArraySize > 1U || Srv->ArraySize > 1U)
                {
                    SrvDim = PS4_3D_SRV_DIM_2D_ARRAY;
                    DepthOrArray = Srv->ArraySize ? Srv->ArraySize : 1U;
                }
                else
                {
                    SrvDim = PS4_3D_SRV_DIM_2D;
                    DepthOrArray = 1U;
                }
                break;
        }

        if (Res->NativeMips || Res->NativeDepth ||
            (Res->NativeMip2d && Srv->MipLevels > 1U && Srv->Ps4Format != PS4_3D_FMT_UNKNOWN &&
             !Ps4WddmIsNativeMip2dColorFormat(Srv->Ps4Format)))
        {
            if (!Ps4FillNativeMipsSrv(Srv, SrvDim, Out, OutAllocOff))
                return FALSE;
            if (HasHardwareResourceMinLod && (Out->MipLevels > 1U || Ps4WddmResourceMinLodSingleMip(Out)))
                Out->Flags |= Ps4PackResourceMinLod(Res->ResourceMinLod, Srv->MostDetailedMip, Out->MipLevels);
            return TRUE;
        }

        Pitch = Sub->RowPitch;
        if (!Ps4Gfx7ArraySpan(0, Sub->SlicePitch, DepthOrArray, 1U, &SpanEnd))
            return FALSE;
        TotalSpan = SpanEnd;
        if (Res->Ps4Format == PS4_3D_FMT_D32_FLOAT_S8X24_UINT || Srv->Ps4Format == PS4_3D_FMT_S8_UINT_IN_Y)
        {
            if (Srv->Ps4Format == PS4_3D_FMT_S8_UINT_IN_Y)
            {
                AllocOff = Ps4StencilOffset(Sub);
                Pitch /= 4U;
            }
            TotalSpan = (UINT64)Pitch * Ps4AlignUpU32(Sub->Height, 8U) * DepthOrArray;
            if (AllocOff >= Res->TotalAllocBytes ||
                TotalSpan > (UINT64)(Res->TotalAllocBytes - AllocOff))
                return FALSE;
        }
        if (TotalSpan > (UINT64)(Res->TotalAllocBytes - AllocOff))
            return FALSE;

        if (!Res->BcExpanded)
        {
            Out->Format = (ULONG)((Srv->Ps4Format != PS4_3D_FMT_UNKNOWN)
                ? Srv->Ps4Format : Res->Ps4Format);
        }
        else
        {
            /* The texels are decoded, so only the encoding of the view is left. */
            Out->Format = Ps4WddmFormatIsSrgb(Srv->Ps4Format) ? PS4_3D_FMT_R8G8B8A8_SRGB : PS4_3D_FMT_R8G8B8A8_UNORM;
        }
        Out->Width = Sub->Width;
        Out->Height = Sub->Height;
        Out->PitchBytes = Pitch;
        Out->ByteSize = (ULONG)TotalSpan;
        Out->Flags = PS4_3D_SRV_FLAG_SET_DIM(SrvDim);
        if (Res->BcTiled)
            Out->Flags |= PS4_3D_SRV_FLAG_BC_1D;
        Out->DepthOrArray = DepthOrArray;
        Out->MipLevels = Srv->MipLevels ? Srv->MipLevels : 1U;
        if (Res->NativeMip2d && Out->MipLevels > 1U && Srv->Subresource < Res->MipLevels &&
            Out->MipLevels <= Res->MipLevels - Srv->Subresource &&
            Ps4WddmIsNativeMip2dColorFormat(Out->Format))
        {
            const PS4_D3D11_SUBRESOURCE *Base = &Res->Subresources[0];
            const PS4_D3D11_SUBRESOURCE *Last = Sub + Out->MipLevels - 1U;
            Out->Width = Base->Width;
            Out->Height = Base->Height;
            Out->PitchBytes = Base->RowPitch;
            Out->Flags |= PS4_3D_SRV_FLAG_NATIVE_MIP2D |
                          ((ULONG)Srv->Subresource << PS4_3D_SRV_MIP2D_FIRST_SHIFT);
            Out->ByteSize = Last->Offset - Base->Offset + Last->SlicePitch;
            AllocOff = Base->Offset;
        }
        if ((Res->BindFlags & D3D10_DDI_BIND_DEPTH_STENCIL) != 0 ||
            Ps4IsDepthFormat(Res->DxgiFormat))
        {
            Out->Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
        }
        if (HasHardwareResourceMinLod &&
            ((Out->Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL ||
             Ps4WddmResourceMinLodSingleMip(Out)))
        {
            Out->Flags |= Ps4PackResourceMinLod(Res->ResourceMinLod,
                                                Srv->MostDetailedMip, Out->MipLevels);
        }
        *OutAllocOff = AllocOff;
        return TRUE;
    }
}

static BOOL
Ps4FillUavBinding(
    const PS4_D3D11_UAV *Uav,
    PS4_3D_SRV_BINDING *Out,
    UINT *OutAllocOff)
{
    const PS4_D3D11_RESOURCE *Res;

    if (Uav == NULL || Uav->Resource == NULL || Uav->Resource->hAllocation == 0)
        return FALSE;
    Res = Uav->Resource;

    if (Uav->IsBuffer)
    {
        UINT Stride = Uav->ElementStride ? Uav->ElementStride : 4U;
        UINT64 Off64 = (UINT64)Uav->FirstElement * (UINT64)Stride;
        UINT64 Size64;
        UINT AllocOff;
        UINT ByteSize;
        BOOL IsTyped;

        if (Off64 >= (UINT64)Res->TotalAllocBytes)
            return FALSE;
        AllocOff = (UINT)Off64;
        Size64 = (UINT64)Uav->NumElements * (UINT64)Stride;
        if (Size64 == 0ULL || Size64 > (UINT64)(Res->ByteSize > AllocOff ? (Res->ByteSize - AllocOff) : 0U))
            ByteSize = (Res->ByteSize > AllocOff) ? (Res->ByteSize - AllocOff) : 0U;
        else
            ByteSize = (UINT)Size64;

        IsTyped = (!Uav->IsRawBuffer && !Uav->IsStructuredBuffer &&
                   Uav->DxgiFormat != DXGI_FORMAT_UNKNOWN);

        Out->Format = (ULONG)Uav->Ps4Format;
        Out->Width = Uav->NumElements;
        Out->Height = 1UL;
        Out->PitchBytes = Stride;
        Out->ByteSize = ByteSize;
        Out->Flags = PS4_3D_SRV_FLAG_BUFFER | (IsTyped ? PS4_3D_SRV_FLAG_TYPED_BUFFER : 0UL);
        Out->DepthOrArray = 1UL;
        Out->MipLevels = 1UL;
        *OutAllocOff = AllocOff;
        return TRUE;
    }
    else
    {
        const PS4_D3D11_SUBRESOURCE *Sub;
        ULONG UavDim = PS4_3D_SRV_DIM_2D;
        UINT DepthOrArray = 1U;
        UINT AllocOff;
        UINT64 AllocOff64;
        UINT64 TotalSpan, SpanEnd;

        if (Uav->Subresource >= Res->SubresourceCount)
            return FALSE;
        Sub = &Res->Subresources[Uav->Subresource];
        AllocOff64 = Sub->Offset;

        switch (Uav->Dimension)
        {
            case D3D10DDIRESOURCE_TEXTURE1D:
                if (Res->ArraySize > 1U || Uav->ArraySize > 1U)
                {
                    UavDim = PS4_3D_SRV_DIM_1D_ARRAY;
                    DepthOrArray = Uav->ArraySize ? Uav->ArraySize : 1U;
                }
                else
                {
                    UavDim = PS4_3D_SRV_DIM_1D;
                    DepthOrArray = 1U;
                }
                break;

            case D3D10DDIRESOURCE_TEXTURE3D:
                UavDim = PS4_3D_SRV_DIM_3D;
                AllocOff64 += (UINT64)Uav->FirstW * Sub->SlicePitch;
                DepthOrArray = Uav->WSize ? Uav->WSize : (Sub->Depth ? Sub->Depth : 1U);
                break;

            case D3D10DDIRESOURCE_TEXTURE2D:
            default:
                if (Res->ArraySize > 1U || Uav->ArraySize > 1U)
                {
                    UavDim = PS4_3D_SRV_DIM_2D_ARRAY;
                    DepthOrArray = Uav->ArraySize ? Uav->ArraySize : 1U;
                }
                else
                {
                    UavDim = PS4_3D_SRV_DIM_2D;
                    DepthOrArray = 1U;
                }
                break;
        }

        if (AllocOff64 >= Res->TotalAllocBytes || AllocOff64 > UINT_MAX)
            return FALSE;
        AllocOff = (UINT)AllocOff64;

        if (!Ps4Gfx7ArraySpan(0, Sub->SlicePitch, DepthOrArray, 1U, &SpanEnd))
            return FALSE;
        TotalSpan = SpanEnd;
        if (TotalSpan > (UINT64)(Res->TotalAllocBytes - AllocOff))
            return FALSE;

        Out->Format = (ULONG)((Uav->Ps4Format != PS4_3D_FMT_UNKNOWN) ? Uav->Ps4Format : Res->Ps4Format);
        Out->Width = Sub->Width;
        Out->Height = Sub->Height;
        Out->PitchBytes = Sub->RowPitch;
        Out->ByteSize = (ULONG)TotalSpan;
        Out->Flags = PS4_3D_SRV_FLAG_SET_DIM(UavDim);
        if (Res->NativeMips)
            Out->Flags |= PS4_3D_SRV_FLAG_PADDED_ROWS;
        Out->DepthOrArray = DepthOrArray;
        Out->MipLevels = 1UL;
        *OutAllocOff = AllocOff;
        return TRUE;
    }
}

static BOOL
Ps4FillPsUavBinding(
    const PS4_D3D11_UAV *Uav,
    const PS4_GCN_PS_UAV *Decl,
    PS4_3D_SRV_BINDING *Out,
    UINT *OutAllocOff)
{
    const PS4_FORMAT_INFO *Format;
    ULONGLONG Span;

    /* The counter of a view has a slot of its own. */
    if (Uav->IsBuffer != (Decl->Dim == PS4_GCN_UAV_BUFFER) || !Ps4FillUavBinding(Uav, Out, OutAllocOff))
        return FALSE;

    switch (Decl->Type)
    {
        case PS4_GCN_PS_UAV_RAW:
            if (!Uav->IsRawBuffer)
                return FALSE;
            break;
        case PS4_GCN_PS_UAV_STRUCTURED:
            if (!Uav->IsStructuredBuffer || Out->PitchBytes != Decl->Stride)
                return FALSE;
            Out->Flags |= PS4_3D_PS_UAV_FLAG_STRUCTURED;
            break;
        default:
            if (Uav->IsBuffer && !(Out->Flags & PS4_3D_SRV_FLAG_TYPED_BUFFER))
                return FALSE;
            /* Shaders often declare float for UNORM and SNORM views. */
            Format = Ps4FormatInfo(Out->Format);
            if (Format->ImgNumber == CIK_IMG_NUM_FORMAT_UINT ? Decl->Type != PS4_GCN_PS_UAV_UINT :
                Format->ImgNumber == CIK_IMG_NUM_FORMAT_SINT ? Decl->Type != PS4_GCN_PS_UAV_SINT :
                Decl->Type == PS4_GCN_PS_UAV_UINT || Decl->Type == PS4_GCN_PS_UAV_SINT)
                return FALSE;
            if (Decl->Atomic && Format->ImgData != CIK_IMG_DATA_FORMAT_32)
                return FALSE;
            break;
    }

    if (!Uav->IsBuffer)
    {
        /* The DDI does not tell a view of one slice from one that is no array. The shader does.
         * A cube is a 2D array for a UAV. */
        const BOOL Is1d = Decl->Dim == PS4_GCN_UAV_TEXTURE1D || Decl->Dim == PS4_GCN_UAV_TEXTURE1DARRAY;
        const BOOL Is3d = Decl->Dim == PS4_GCN_UAV_TEXTURE3D;
        const BOOL Array = Decl->Dim == PS4_GCN_UAV_TEXTURE1DARRAY || Decl->Dim == PS4_GCN_UAV_TEXTURE2DARRAY;
        const ULONG Dim = Is3d ? PS4_3D_SRV_DIM_3D :
                          Is1d ? (Array ? PS4_3D_SRV_DIM_1D_ARRAY : PS4_3D_SRV_DIM_1D) :
                                 (Array ? PS4_3D_SRV_DIM_2D_ARRAY : PS4_3D_SRV_DIM_2D);

        if (Is1d != (Uav->Dimension == D3D10DDIRESOURCE_TEXTURE1D) ||
            Is3d != (Uav->Dimension == D3D10DDIRESOURCE_TEXTURE3D))
            return FALSE;
        if (!Array && !Is3d)
        {
            Out->ByteSize /= Out->DepthOrArray;
            Out->DepthOrArray = 1UL;
        }
        Out->Flags = (Out->Flags & ~PS4_3D_SRV_FLAG_DIM_MASK) | PS4_3D_SRV_FLAG_SET_DIM(Dim);
    }

    return Ps4WddmValidPsUav(Out, *OutAllocOff, &Span);
}

/* Appends the UAVs of the pixel shader, from the first to the last that it declares. The
 * caller has reserved Ps4ExtSectionBytes and Count patches. */
static VOID
Ps4EmitPsUavs(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, UINT First, UINT Count,
              const PS4_3D_SRV_BINDING *Bindings, const UINT *Offsets)
{
    PS4_3D_SRV_BINDING *Uavs;
    UINT i;

    if (Count == 0U)
        return;
    Uavs = Ps4AppendExtSection(Cmd, PS4_3D_EXT_STAGE_PS_UAV, First, Count);
    for (i = 0; i < Count; ++i)
    {
        PS4_D3D11_RESOURCE *Res;

        Uavs[i] = Bindings[First + i];
        if (Uavs[i].ByteSize == 0U)
            continue; /* Not declared or not bound. */
        Res = Dev->PsUavs[First + i]->Resource;
        Ps4AddPatchAddr(Dev, CmdOff, (UINT)((BYTE *)&Uavs[i].Address - (BYTE *)Cmd), Res->hAllocation,
                        Offsets[First + i], TRUE);
        Ps4MarkResourceQueued(Dev, Res);
    }
}

/* The number of slots from the first to the last one in the mask. */
static UINT
Ps4SlotRange(UINT Mask, UINT *First)
{
    UINT Count = 0U;

    *First = 0U;
    while (Mask != 0U && ((Mask >> *First) & 1U) == 0U)
        ++*First;
    while ((Mask >> *First) >> Count)
        ++Count;
    return Count;
}

/* The same for the counters that the pixel shader uses. One without a buffer keeps no value. */
static VOID
Ps4EmitPsUavCounters(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, UINT Mask)
{
    PS4_3D_SRV_BINDING *Counters;
    UINT First, Count = Ps4SlotRange(Mask, &First), i;

    if (Count == 0U)
        return;
    Counters = Ps4AppendExtSection(Cmd, PS4_3D_EXT_STAGE_PS_UAV, PS4_3D_PS_UAV_COUNTER_SLOT(First), Count);
    for (i = 0; i < Count; ++i)
    {
        PS4_D3D11_UAV *Uav = Dev->PsUavs[First + i];

        if (((Mask >> (First + i)) & 1U) == 0U || Uav == NULL || Uav->hCounterAllocation == 0)
            continue;
        Counters[i].Format = PS4_3D_FMT_R32_UINT;
        Counters[i].Width = Counters[i].Height = Counters[i].DepthOrArray = Counters[i].MipLevels = 1UL;
        Counters[i].PitchBytes = Counters[i].ByteSize = PS4_3D_CS_COUNTER_BYTES;
        Counters[i].Flags = PS4_3D_SRV_FLAG_BUFFER;
        Ps4AddPatchAddr(Dev, CmdOff, (UINT)((BYTE *)&Counters[i].Address - (BYTE *)Cmd), Uav->hCounterAllocation,
                        0, TRUE);
        Uav->CounterLastQueuedBatch = Dev->CurrentBatch;
    }
}

static BOOL
Ps4EncodeClearUavUint(
    PS4_3D_SRV_BINDING *Binding,
    const UINT Values[4],
    ULONG OutBits[4])
{
    UINT Mask = MAXUINT;
    UINT i;

    /* Use a layout-compatible UINT descriptor so the store preserves bits
     * instead of converting to float, normalizing, or saturating. */
    switch (Binding->Format)
    {
        case PS4_3D_FMT_A8_UNORM:
            Binding->Format = PS4_3D_FMT_R8_UINT;
            OutBits[0] = Values[3] & 0xffU;
            return TRUE;
        case PS4_3D_FMT_R8_UNORM:
        case PS4_3D_FMT_R8_SNORM:
        case PS4_3D_FMT_R8_UINT:
        case PS4_3D_FMT_R8_SINT:
            Binding->Format = PS4_3D_FMT_R8_UINT;
            Mask = 0xffU;
            break;
        case PS4_3D_FMT_R8G8_UNORM:
        case PS4_3D_FMT_R8G8_SNORM:
        case PS4_3D_FMT_R8G8_UINT:
        case PS4_3D_FMT_R8G8_SINT:
            Binding->Format = PS4_3D_FMT_R8G8_UINT;
            Mask = 0xffU;
            break;
        case PS4_3D_FMT_B8G8R8A8_UNORM:
            Binding->Format = PS4_3D_FMT_R8G8B8A8_UINT;
            OutBits[0] = Values[2] & 0xffU;
            OutBits[1] = Values[1] & 0xffU;
            OutBits[2] = Values[0] & 0xffU;
            OutBits[3] = Values[3] & 0xffU;
            return TRUE;
        case PS4_3D_FMT_R8G8B8A8_UNORM:
        case PS4_3D_FMT_R8G8B8A8_SNORM:
        case PS4_3D_FMT_R8G8B8A8_UINT:
        case PS4_3D_FMT_R8G8B8A8_SINT:
            Binding->Format = PS4_3D_FMT_R8G8B8A8_UINT;
            Mask = 0xffU;
            break;
        case PS4_3D_FMT_R16_UNORM:
        case PS4_3D_FMT_R16_SNORM:
        case PS4_3D_FMT_R16_FLOAT:
        case PS4_3D_FMT_R16_UINT:
        case PS4_3D_FMT_R16_SINT:
            Binding->Format = PS4_3D_FMT_R16_UINT;
            Mask = 0xffffU;
            break;
        case PS4_3D_FMT_R16G16_UNORM:
        case PS4_3D_FMT_R16G16_SNORM:
        case PS4_3D_FMT_R16G16_FLOAT:
        case PS4_3D_FMT_R16G16_UINT:
        case PS4_3D_FMT_R16G16_SINT:
            Binding->Format = PS4_3D_FMT_R16G16_UINT;
            Mask = 0xffffU;
            break;
        case PS4_3D_FMT_R16G16B16A16_UNORM:
        case PS4_3D_FMT_R16G16B16A16_SNORM:
        case PS4_3D_FMT_R16G16B16A16_FLOAT:
        case PS4_3D_FMT_R16G16B16A16_UINT:
        case PS4_3D_FMT_R16G16B16A16_SINT:
            Binding->Format = PS4_3D_FMT_R16G16B16A16_UINT;
            Mask = 0xffffU;
            break;
        case PS4_3D_FMT_R32_FLOAT:
        case PS4_3D_FMT_R32_SINT:
        case PS4_3D_FMT_R32_UINT:
            Binding->Format = PS4_3D_FMT_R32_UINT;
            break;
        case PS4_3D_FMT_R32G32_FLOAT:
        case PS4_3D_FMT_R32G32_SINT:
        case PS4_3D_FMT_R32G32_UINT:
            Binding->Format = PS4_3D_FMT_R32G32_UINT;
            break;
        case PS4_3D_FMT_R32G32B32A32_FLOAT:
        case PS4_3D_FMT_R32G32B32A32_SINT:
        case PS4_3D_FMT_R32G32B32A32_UINT:
            Binding->Format = PS4_3D_FMT_R32G32B32A32_UINT;
            break;
        case PS4_3D_FMT_R10G10B10A2_UNORM:
        case PS4_3D_FMT_R10G10B10A2_UINT:
            Binding->Format = PS4_3D_FMT_R32_UINT;
            OutBits[0] = (Values[0] & 0x3ffU) | ((Values[1] & 0x3ffU) << 10) |
                         ((Values[2] & 0x3ffU) << 20) | ((Values[3] & 3U) << 30);
            return TRUE;
        case PS4_3D_FMT_R11G11B10_FLOAT:
            Binding->Format = PS4_3D_FMT_R32_UINT;
            OutBits[0] = (Values[0] & 0x7ffU) | ((Values[1] & 0x7ffU) << 11) |
                         ((Values[2] & 0x3ffU) << 22);
            return TRUE;
        default:
            return FALSE;
    }

    for (i = 0; i < 4U; ++i)
        OutBits[i] = Values[i] & Mask;
    return TRUE;
}

static BOOL
Ps4QueueClearUav(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Res,
                const PS4_3D_SRV_BINDING *Binding, UINT Offset, const ULONG Bits[4], BOOL Float)
{
    PS4_D3D11_QUERY *Predicate;
    UINT Bindings;
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;

    if (Res->MsaaSamples)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return FALSE;
    }
    if (!Ps4PredicateAllows(Dev, Dev->HasExperimentalPredication))
        return TRUE;
    Predicate = Ps4GetDrawPredicate(Dev);
    Bindings = Predicate ? 2U : 1U;
    if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), Bindings, Bindings))
        return FALSE;

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_CLEAR_UAV);
    Cmd->CsUavs[0] = *Binding;
    memcpy(Cmd->ClearUavUint, Bits, sizeof(Cmd->ClearUavUint));
    Cmd->ClearUavIsFloat = Float ? 1UL : 0UL;

    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                    Res->hAllocation, Offset, TRUE);
    Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
    Ps4MarkResourceQueued(Dev, Res);
    Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
    return TRUE;
}

static VOID APIENTRY
Ps4ClearUnorderedAccessViewUint(
    D3D10DDI_HDEVICE hDevice,
    D3D11DDI_HUNORDEREDACCESSVIEW hUAV,
    const UINT Values[4])
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_UAV *Uav = (PS4_D3D11_UAV *)hUAV.pDrvPrivate;
    PS4_3D_SRV_BINDING UavBinding;
    UINT AllocOff = 0;
    ULONG ClearBits[4] = {0};

    if (Dev == NULL || Uav == NULL || Values == NULL)
        return;

    ZeroMemory(&UavBinding, sizeof(UavBinding));
    if (!Ps4FillUavBinding(Uav, &UavBinding, &AllocOff))
        return;
    if (Uav->IsRawBuffer || Uav->IsStructuredBuffer)
        ClearBits[0] = Values[0];
    else if (!Ps4EncodeClearUavUint(&UavBinding, Values, ClearBits))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    Ps4QueueClearUav(Dev, Uav->Resource, &UavBinding, AllocOff, ClearBits, FALSE);
}

static VOID APIENTRY
Ps4ClearUnorderedAccessViewFloat(
    D3D10DDI_HDEVICE hDevice,
    D3D11DDI_HUNORDEREDACCESSVIEW hUAV,
    const FLOAT Values[4])
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_UAV *Uav = (PS4_D3D11_UAV *)hUAV.pDrvPrivate;
    PS4_3D_SRV_BINDING UavBinding;
    UINT AllocOff = 0;
    ULONG ClearBits[4];
    BOOL Signed;

    if (Dev == NULL || Uav == NULL || Values == NULL)
        return;
    /* Per D3D11 spec, ClearUnorderedAccessViewFloat only applies to FLOAT/UNORM/SNORM UAVs */
    if (Uav->IsRawBuffer || Uav->IsStructuredBuffer || Ps4IntegerFormatBits(Uav->DxgiFormat, &Signed))
        return;

    ZeroMemory(&UavBinding, sizeof(UavBinding));
    if (!Ps4FillUavBinding(Uav, &UavBinding, &AllocOff))
        return;

    memcpy(ClearBits, Values, sizeof(ClearBits));
    Ps4QueueClearUav(Dev, Uav->Resource, &UavBinding, AllocOff, ClearBits, TRUE);
}

static BOOL
Ps4ClearUnorderedAccessViewRect(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_UAV *Uav,
    const D3D10_DDI_RECT *Rect,
    const FLOAT Color[4])
{
    PS4_3D_SRV_BINDING Binding;
    PS4_D3D11_RESOURCE *Resource;
    UINT AllocOff = 0;
    UINT64 RectOffset = 0;
    ULONG ClearBits[4] = {0};
    UINT Stride, IntegerBits;
    BOOL Signed, IsFloat = FALSE;

    if (Dev == NULL || Uav == NULL || Uav->Resource == NULL ||
        Rect == NULL || Color == NULL ||
        Rect->left < 0 || Rect->top < 0 ||
        Rect->left > Rect->right || Rect->top > Rect->bottom)
        return FALSE;
    if (Rect->left == Rect->right || Rect->top == Rect->bottom)
        return TRUE;
    if (Uav->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return FALSE;
    }

    Resource = Uav->Resource;
    ZeroMemory(&Binding, sizeof(Binding));
    if (!Ps4FillUavBinding(Uav, &Binding, &AllocOff))
        return FALSE;
    if (Uav->IsBuffer)
    {
        if (Rect->top != 0 || Rect->bottom != 1 ||
            (UINT)Rect->right > Binding.Width)
            return FALSE;
        Stride = Binding.PitchBytes != 0 ?
            Binding.PitchBytes : 4U;
        RectOffset = (UINT64)(UINT)Rect->left * Stride;
        Binding.Width =
            (UINT)(Rect->right - Rect->left);
        Binding.ByteSize =
            Binding.Width * Stride;
        Binding.DepthOrArray = 1UL;
    }
    else
    {
        UINT BytesPerPixel =
            Ps4DxgiFormatBpp(Uav->DxgiFormat);

        if (BytesPerPixel == 0 ||
            (UINT)Rect->right > Binding.Width ||
            (UINT)Rect->bottom > Binding.Height)
            return FALSE;
        RectOffset =
            (UINT64)(UINT)Rect->top * Binding.PitchBytes +
            (UINT64)(UINT)Rect->left * BytesPerPixel;
        if (RectOffset > Binding.ByteSize)
            return FALSE;
        Binding.Width =
            (UINT)(Rect->right - Rect->left);
        Binding.Height =
            (UINT)(Rect->bottom - Rect->top);
        Binding.ByteSize -= (ULONG)RectOffset;
    }

    if (RectOffset > UINT_MAX - AllocOff ||
        RectOffset > Resource->TotalAllocBytes - AllocOff)
        return FALSE;
    AllocOff += (UINT)RectOffset;

    IntegerBits = Ps4IntegerFormatBits(
        Uav->DxgiFormat, &Signed);
    if (IntegerBits != 0 ||
        Uav->IsRawBuffer || Uav->IsStructuredBuffer)
    {
        UINT Values[4], i;

        if (Uav->IsRawBuffer || Uav->IsStructuredBuffer)
        {
            ClearBits[0] = Ps4WddmFloatToClearInteger(
                Color[0], 32U, FALSE);
        }
        else
        {
            for (i = 0; i < 4U; ++i)
                Values[i] = Ps4WddmFloatToClearInteger(
                    Color[i],
                    IntegerBits == 10U && i == 3U ?
                        2U : IntegerBits,
                    Signed);
            if (!Ps4EncodeClearUavUint(
                    &Binding, Values, ClearBits))
                return FALSE;
        }
    }
    else
    {
        memcpy(ClearBits, Color, sizeof(ClearBits));
        IsFloat = TRUE;
    }

    return Ps4QueueClearUav(
        Dev, Resource, &Binding, AllocOff,
        ClearBits, IsFloat);
}

static HRESULT
Ps4RecordQuerySample(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY_STREAM *Stream,
                     PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, BOOL HasPixelShader);

static PS4_D3D11_QUERY *
Ps4GetDrawPredicate(PS4_D3D11_DEVICE *Dev)
{
    PS4_D3D11_QUERY *Q = Dev->PredicationQuery;
    return Dev->HasGpuPredication && Q &&
           Q->Type == D3D10DDI_QUERY_OCCLUSIONPREDICATE &&
           !Q->Active && Q->Ended && Q->PredicateReady &&
           Q->PredicateAllocation && SUCCEEDED(Q->SampleError) ? Q : NULL;
}

static VOID
Ps4PatchDrawPredicate(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY *Q,
                      PS4_WDDM_3D_CMD *Cmd, UINT CmdOff)
{
    UINT Offset;
    if (!Q)
        return;
    /* D3D skips the command when the query result equals PredicateValue. */
    Offset = Dev->PredicateValue ? FIELD_OFFSET(PS4_3D_OCCLUSION_PREDICATE, WhenOccluded) :
                                   FIELD_OFFSET(PS4_3D_OCCLUSION_PREDICATE, WhenVisible);
    Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    Ps4AddPatchAddr(Dev, CmdOff, PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd),
                    Q->PredicateAllocation, Offset, FALSE);
    Q->PredicateBatch = Dev->CurrentBatch;
}

static PS4_D3D11_QUERY_STREAM *Ps4GetQueryStream(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_QUERY *Query);
static HRESULT Ps4ReadQuerySamples(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY_STREAM *Stream,
                                   PS4_D3D11_QUERY *Query, BOOL DoNotFlush, BOOL Wait);

/* Without a sample of every draw, a query must not hide what one of them could have drawn. */
static UINT64
Ps4VisibleSamples(const PS4_D3D11_QUERY *Query)
{
    return Query->SamplesPassed == 0 && Query->Missed ? 1 : Query->SamplesPassed;
}

/* Asks whether a command that D3D predicates has to run. The GPU decides about a command that
 * can carry the predicate. For the others this waits for the query once, and the answer holds
 * until the next SetPredication, because an application cannot issue a bound query again. */
static BOOL
Ps4PredicateAllows(PS4_D3D11_DEVICE *Dev, BOOL GpuCapable)
{
    PS4_D3D11_QUERY *Query = Dev->PredicationQuery;
    BOOL Hint, Result;
    HRESULT Hr;

    if (Dev->PredicateSkipQuery != NULL)
        return FALSE;
    if (Query == NULL || (GpuCapable && Ps4GetDrawPredicate(Dev) != NULL))
        return TRUE;

    Dev->PredicationQuery = NULL;
    if (!Query->Ended)
        return TRUE; /* There is no result yet to skip for. */
    Hint = (Query->MiscFlags & D3D10DDI_QUERY_MISCFLAG_PREDICATEHINT) != 0;
    Hr = Ps4ReadQuerySamples(Dev, Ps4GetQueryStream(Dev, Query), Query, Hint, !Hint);
    if (Ps4IsWasStillDrawing(Hr))
        return TRUE; /* A hint does not wait. */
    if (FAILED(Hr))
    {
        OutputDebugStringA("ps4d3d11: GPU predicate lost\n");
        Ps4SetError(Dev, D3DDDIERR_DEVICEREMOVED);
        Dev->PredicateSkipQuery = Query;
        return FALSE;
    }
    Result = Query->Type == D3D10DDI_QUERY_OCCLUSIONPREDICATE ? Ps4VisibleSamples(Query) != 0 :
                                                                Query->SoWritten != Query->SoNeeded;
    if (Result == (Dev->PredicateValue != FALSE))
        Dev->PredicateSkipQuery = Query;
    return Dev->PredicateSkipQuery == NULL;
}

/* The SRVs of one stage that a record carries in sections. */
typedef struct _PS4_EXT_SRVS
{
    ULONG Stage;                 /* PS4_3D_EXT_STAGE_* */
    UINT BaseSlots;              /* Mask of the slots below 16; the rest always belong to sections. */
    const UCHAR *Slots;          /* t# per table slot; NULL if the stage has no sections. */
    PS4_D3D11_SRV *const *Views; /* By t#. */
    BOOL VolumeMips;             /* The program reads mips of volumes through the tables of the base slots. */
    const PS4_D3D11_VERTEX_STREAM *Vbs; /* Vertex buffers of the slots from PS4_GCN_FIRST_VB_SRV. */
    UINT VbCount;
} PS4_EXT_SRVS;

/* The vertex buffer of a slot, or NULL if it is for a view. */
static const PS4_D3D11_VERTEX_STREAM *
Ps4ExtSrvVb(const PS4_EXT_SRVS *Srvs, UINT Slot)
{
    return Slot >= PS4_GCN_FIRST_VB_SRV && Slot - PS4_GCN_FIRST_VB_SRV < Srvs->VbCount ?
           &Srvs->Vbs[Slot - PS4_GCN_FIRST_VB_SRV] : NULL;
}

static BOOL
Ps4IsExtSrvSlot(const PS4_EXT_SRVS *Srvs, UINT Slot)
{
    if (Ps4ExtSrvVb(Srvs, Slot) != NULL)
        return TRUE;
    return Srvs->Slots[Slot] != PS4_GCN_UNUSED_BINDING &&
           (Slot >= PS4_3D_SRV_BASE_SLOTS || (Srvs->BaseSlots & (1U << Slot)) != 0);
}

/* Sets the size of the extension, 0 if there are no sections. Fails for a view
 * that no section can hold. */
static BOOL
Ps4MeasureExtSrvs(const PS4_EXT_SRVS *Stages, UINT StageCount, UINT *Bytes, UINT *Bindings)
{
    UINT i, Slot, Sections = 0;

    *Bindings = 0;
    for (i = 0; i < StageCount; ++i)
    {
        BOOL InRun = FALSE;

        for (Slot = 0; Stages[i].Slots != NULL && Slot < PS4_3D_SRV_SLOTS; ++Slot)
        {
            const PS4_D3D11_SRV *Srv;
            BOOL Used = Ps4IsExtSrvSlot(&Stages[i], Slot);

            Sections += Used && !InRun;
            InRun = Used;
            if (!Used)
                continue;
            ++*Bindings;
            if (Ps4ExtSrvVb(&Stages[i], Slot) != NULL)
            {
                /* The shader has a view in the slot of a vertex buffer. */
                if (Stages[i].Slots[Slot] != PS4_GCN_UNUSED_BINDING)
                    return FALSE;
                continue;
            }
            /* The mip tables of a volume are built from the fixed record. The compiler gives
             * them to base slots only, so the volumes of other slots do not need them. */
            Srv = Stages[i].Views[Stages[i].Slots[Slot]];
            if (Srv == NULL || Srv->IsBuffer || Srv->Dimension != D3D10DDIRESOURCE_TEXTURE3D)
                continue;
            if (Stages[i].VolumeMips && Slot < PS4_3D_SRV_BASE_SLOTS)
                return FALSE;
            /* The descriptor of a linear volume has level 0 only: sampling would read the
             * wrong mip. Native mip chains do not have this limit. */
            if (Srv->Resource != NULL && !Srv->Resource->NativeMips && Srv->MipLevels > 1U)
                return FALSE;
        }
    }
    *Bytes = Sections == 0 ? 0 :
        (UINT)(sizeof(PS4_3D_EXT_HEADER) + Sections * sizeof(PS4_3D_EXT_SECTION) +
               *Bindings * sizeof(PS4_3D_SRV_BINDING));
    return TRUE;
}

/* Appends the sections of Stages, which are in stage order, to the record. The
 * caller has reserved what Ps4MeasureExtSrvs returned. */
static VOID
Ps4EmitExtSrvs(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff,
               const PS4_EXT_SRVS *Stages, UINT StageCount)
{
    PS4_3D_EXT_HEADER *Header = (PS4_3D_EXT_HEADER *)(Cmd + 1);
    UINT Offset = (UINT)(sizeof(*Cmd) + sizeof(*Header));
    UINT i, Slot;

    Header->Magic = PS4_3D_EXT_MAGIC;
    Header->SectionCount = 0;
    for (i = 0; i < StageCount; ++i)
    {
        PS4_3D_EXT_SECTION *Section = NULL;

        for (Slot = 0; Stages[i].Slots != NULL && Slot < PS4_3D_SRV_SLOTS; ++Slot)
        {
            const PS4_D3D11_VERTEX_STREAM *Vb;
            PS4_D3D11_SRV *Srv;
            PS4_3D_SRV_BINDING *Binding;
            UINT AllocOff = 0;

            if (!Ps4IsExtSrvSlot(&Stages[i], Slot))
            {
                Section = NULL;
                continue;
            }
            if (Section == NULL)
            {
                Section = (PS4_3D_EXT_SECTION *)((BYTE *)Cmd + Offset);
                Offset += (UINT)sizeof(*Section);
                Section->Stage = Stages[i].Stage;
                Section->FirstSlot = Slot;
                Section->Count = 0;
                Section->Reserved = 0;
                ++Header->SectionCount;
            }
            Binding = (PS4_3D_SRV_BINDING *)((BYTE *)Cmd + Offset);
            ZeroMemory(Binding, sizeof(*Binding));
            Vb = Ps4ExtSrvVb(&Stages[i], Slot);
            if (Vb != NULL)
            {
                if (Vb->Resource != NULL && Vb->Resource->hAllocation != 0 &&
                    Vb->Offset < Vb->Resource->ByteSize && Vb->Offset < Vb->Resource->TotalAllocBytes)
                {
                    /* The same descriptor as in the vertex buffer slots. */
                    Binding->Format = PS4_3D_FMT_R32_FLOAT;
                    Binding->Width = Vb->Stride;
                    Binding->Height = Binding->DepthOrArray = Binding->MipLevels = 1U;
                    Binding->PitchBytes = 4U;
                    Binding->ByteSize = Vb->Resource->ByteSize - Vb->Offset;
                    Binding->Flags = PS4_3D_SRV_FLAG_BUFFER;
                    Ps4AddPatchAddr(Dev, CmdOff, Offset + FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                                    Vb->Resource->hAllocation, Vb->Offset, FALSE);
                    Ps4MarkResourceQueued(Dev, Vb->Resource);
                }
                Offset += (UINT)sizeof(*Binding);
                ++Section->Count;
                continue;
            }
            Srv = Stages[i].Views[Stages[i].Slots[Slot]];
            if (Ps4FillSrvBinding(Srv, Binding, &AllocOff, Dev->HasHardwareResourceMinLod) &&
                Binding->ByteSize != 0)
            {
                if ((Binding->Flags & PS4_3D_SRV_FLAG_BC_1D) != 0)
                    Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_BC_1D;
                if (Binding->Flags & PS4_3D_SRV_MSAA_MASK)
                    Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_SRV;
                Ps4AddPatchAddr(Dev, CmdOff, Offset + FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                                Srv->Resource->hAllocation, AllocOff, FALSE);
                Ps4MarkResourceQueued(Dev, Srv->Resource);
            }
            else
                ZeroMemory(Binding, sizeof(*Binding)); /* An unbound slot. */
            Offset += (UINT)sizeof(*Binding);
            ++Section->Count;
        }
    }
    Cmd->Size = Offset;
}

static VOID
Ps4EmitDispatch(
    PS4_D3D11_DEVICE *Dev,
    BOOL Indirect,
    UINT ThreadGroupCountX,
    UINT ThreadGroupCountY,
    UINT ThreadGroupCountZ,
    PS4_D3D11_RESOURCE *IndirectBuf,
    UINT IndirectOffset)
{
    PS4_D3D11_SHADER_VARIANT *CsVar;
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;
    UINT i, ExtraPatches, ExtBytes, ExtBindings;
    PS4_EXT_SRVS ExtSrvs = {0};
    PS4_D3D11_QUERY *Predicate;

    if (Dev == NULL || Dev->Cs == NULL || !Dev->Cs->IsSupportedStage)
        return;
    if (!Dev->HasHardwareCompute)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    CsVar = &Dev->Cs->DefaultVariant;
    if (!CsVar->Valid || CsVar->hCodeAllocation == 0)
        return;

    if (!Indirect)
    {
        if (ThreadGroupCountX == 0U || ThreadGroupCountY == 0U || ThreadGroupCountZ == 0U)
            return;
    }
    else
    {
        if (IndirectBuf == NULL || IndirectBuf->hAllocation == 0 ||
            (IndirectOffset & 3U) != 0U ||
            IndirectOffset >= IndirectBuf->TotalAllocBytes ||
            IndirectOffset + 12U > IndirectBuf->ByteSize)
        {
            return;
        }
    }

    if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredication))
        return;
    Predicate = Ps4GetDrawPredicate(Dev);
    ExtSrvs.Stage = PS4_3D_EXT_STAGE_CS;
    ExtSrvs.BaseSlots = 0;
    ExtSrvs.Slots = CsVar->SrvSlots;
    ExtSrvs.Views = Dev->CsSrvs;
    ExtSrvs.VolumeMips = CsVar->UsesVolumeMipLoads;
    if (!Ps4MeasureExtSrvs(&ExtSrvs, 1, &ExtBytes, &ExtBindings) ||
        (ExtBytes != 0 && !Dev->HasExperimentalSrvExt))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (FAILED(Ps4EnsureScratchRing(Dev, CsVar->ScratchBytesPerWave)))
    {
        Ps4SetError(Dev, E_OUTOFMEMORY);
        return;
    }
    ExtraPatches = (Dev->PipelineStats.ActiveQueries != 0) + (Predicate != NULL) + ExtBindings +
                   (CsVar->ScratchBytesPerWave != 0U);
    if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD) + ExtBytes +
                                   Ps4ExtSectionBytes(CsVar->ScratchBytesPerWave != 0U, ExtBytes),
                               PS4_D3D11_MAX_ALLOCS_PER_CMD + ExtraPatches,
                               PS4_D3D11_MAX_PATCHES_PER_CMD + ExtraPatches))
    {
        return;
    }

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_DISPATCH);
    if (CsVar->UsedUavCounterMask != 0U)
    {
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
        if (CsVar->UsesVolumeMipLoads)
            Cmd->CsCounters.Flags = PS4_3D_CS_COUNTER_VOLUME_MIPS;
    }
    else if (CsVar->UsesVolumeMipLoads)
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;

    Cmd->DispatchFlags = Indirect ? PS4_3D_DISPATCH_INDIRECT : 0UL;
    Cmd->DispatchGroups[0] = Indirect ? 0UL : ThreadGroupCountX;
    Cmd->DispatchGroups[1] = Indirect ? 0UL : ThreadGroupCountY;
    Cmd->DispatchGroups[2] = Indirect ? 0UL : ThreadGroupCountZ;
    Cmd->ThreadGroupSize[0] = CsVar->ThreadGroupSize[0] ? CsVar->ThreadGroupSize[0] : 1UL;
    Cmd->ThreadGroupSize[1] = CsVar->ThreadGroupSize[1] ? CsVar->ThreadGroupSize[1] : 1UL;
    Cmd->ThreadGroupSize[2] = CsVar->ThreadGroupSize[2] ? CsVar->ThreadGroupSize[2] : 1UL;

    /* Compute Shader */
    Cmd->Cs.CodeSizeBytes = CsVar->CodeSizeBytes;
    Cmd->Cs.PgmRsrc1 = CsVar->PgmRsrc1;
    Cmd->Cs.PgmRsrc2 = CsVar->PgmRsrc2;
    Cmd->Cs.ParamCount = CsVar->LdsBytes;
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress),
                    CsVar->hCodeAllocation, 0, FALSE);
    CsVar->LastQueuedBatch = Dev->CurrentBatch;

    /* Indirect dispatch argument buffer (3 x UINT: ThreadGroupCountX/Y/Z) */
    if (Indirect)
    {
        Cmd->IndirectBufferByteSize = 12UL;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress),
                        IndirectBuf->hAllocation, IndirectOffset, FALSE);
        Ps4MarkResourceQueued(Dev, IndirectBuf);
    }

    /* CS Constant Buffers 0..PS4_3D_MAX_PS_CBS-1 (reuses Cmd->PsCbs) */
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
    {
        UINT Slot = CsVar->CbSlots[i];
        PS4_D3D11_RESOURCE *Cb = (Slot != PS4_GCN_UNUSED_BINDING) ? Dev->CsConstantBuffers[Slot] : NULL;
        UINT AllocationOffset, ByteSize;
        if (Cb != NULL && Cb->hAllocation != 0 &&
            Ps4ResolveConstantBufferRange(
                Cb,
                Dev->CsConstantFirst[Slot],
                Dev->CsConstantCount[Slot],
                &AllocationOffset,
                &ByteSize))
        {
            Cmd->PsCbs[i].ByteSize = ByteSize;
            Cmd->PsCbs[i].Stride = 0;
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs) +
                                i * sizeof(PS4_3D_BUFFER_BINDING) +
                                FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
                            Cb->hAllocation, AllocationOffset, FALSE);
            Ps4MarkResourceQueued(Dev, Cb);
        }
    }

    /* CS SRVs 0..PS4_3D_MAX_PS_SRVS-1 (reuses Cmd->PsSrvs) */
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        UINT Slot = CsVar->SrvSlots[i];
        PS4_D3D11_SRV *Srv = (Slot != PS4_GCN_UNUSED_BINDING) ? Dev->CsSrvs[Slot] : NULL;
        UINT AllocOff = 0;
        if (Ps4FillSrvBinding(Srv, &Cmd->PsSrvs[i], &AllocOff, Dev->HasHardwareResourceMinLod))
        {
            if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0)
                Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_BC_1D;
            if (Cmd->PsSrvs[i].Flags & PS4_3D_SRV_MSAA_MASK)
                Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_SRV;
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) +
                                i * sizeof(PS4_3D_SRV_BINDING) +
                                FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                            Srv->Resource->hAllocation, AllocOff, FALSE);
            Ps4MarkResourceQueued(Dev, Srv->Resource);
        }
    }

    if (ExtBytes != 0)
        Ps4EmitExtSrvs(Dev, Cmd, CmdOff, &ExtSrvs, 1);
    Ps4EmitScratchRing(Dev, Cmd, CmdOff, CsVar->ScratchBytesPerWave);

    /* CS Samplers 0..PS4_3D_MAX_PS_SAMPLERS-1 (reuses Cmd->PsSamplers) */
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        UINT Slot = CsVar->SamplerSlots[i];
        const PS4_D3D11_SAMPLER_STATE *Samp =
            (Slot != PS4_GCN_UNUSED_BINDING) ? Dev->CsSamplers[Slot] : NULL;
        Cmd->PsSamplers[i] = Samp ? Samp->Desc : Dev->DefaultSamplerState.Desc;
    }

    /* CS UAVs 0..PS4_3D_MAX_CS_UAVS-1 (patched with IsWrite = TRUE) */
    for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        PS4_D3D11_UAV *Uav = Dev->CsUavs[i];
        UINT AllocOff = 0;
        if (Ps4FillUavBinding(Uav, &Cmd->CsUavs[i], &AllocOff))
        {
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs) +
                                i * sizeof(PS4_3D_SRV_BINDING) +
                                FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                            Uav->Resource->hAllocation, AllocOff, TRUE);
            Ps4MarkResourceQueued(Dev, Uav->Resource);
            if ((CsVar->UsedUavCounterMask & (1U << i)) != 0U && Uav->hCounterAllocation != 0)
            {
                Cmd->CsCounters.Mask |= 1UL << i;
                Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_CS_COUNTER_PATCH_OFFSET(i),
                                Uav->hCounterAllocation, 0, TRUE);
                Uav->CounterLastQueuedBatch = Dev->CurrentBatch;
            }
        }
    }

    if (Dev->PipelineStats.ActiveQueries != 0)
        Ps4RecordQuerySample(Dev, &Dev->PipelineStats, Cmd, CmdOff, FALSE);
    Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);
    Dev->CommandOffset += Cmd->Size;
    /* The legacy path cannot observe group counts for indirect dispatch. */
    if (!Indirect)
        Dev->TotalCsInvocations += (UINT64)ThreadGroupCountX * ThreadGroupCountY * ThreadGroupCountZ *
            Cmd->ThreadGroupSize[0] * Cmd->ThreadGroupSize[1] * Cmd->ThreadGroupSize[2];
}

static VOID APIENTRY
Ps4Dispatch(
    D3D10DDI_HDEVICE hDevice,
    UINT ThreadGroupCountX,
    UINT ThreadGroupCountY,
    UINT ThreadGroupCountZ)
{
    Ps4EmitDispatch((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                    FALSE, ThreadGroupCountX, ThreadGroupCountY, ThreadGroupCountZ,
                    NULL, 0);
}

static VOID APIENTRY
Ps4DispatchIndirect(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hBufferForArgs,
    UINT AlignedByteOffsetForArgs)
{
    Ps4EmitDispatch((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                    TRUE, 0, 0, 0,
                    (PS4_D3D11_RESOURCE *)hBufferForArgs.pDrvPrivate,
                    AlignedByteOffsetForArgs);
}

static HRESULT
Ps4AcquireQueryPage(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY_STREAM *Stream,
                    PS4_D3D11_QUERY_PAGE **OutPage)
{
    PS4_D3D11_QUERY_PAGE **Link;
    PS4_D3D11_QUERY_PAGE *Page = NULL;
    VOID *Data = NULL;
    HRESULT Hr;

    for (Link = &Stream->Spare; *Link != NULL; Link = &(*Link)->Next)
    {
        if ((*Link)->Batch == Dev->CurrentBatch || (*Link)->PredicateReadBatch == Dev->CurrentBatch)
            continue; /* This allocation can still be in the UMD command buffer. */

        Hr = Ps4LockAllocation(Dev, (*Link)->Allocation, FALSE, TRUE, TRUE, FALSE, &Data);
        if (Ps4IsWasStillDrawing(Hr))
            continue;
        if (FAILED(Hr))
            return Hr;

        Page = *Link;
        *Link = Page->Next;
        break;
    }

    if (Page == NULL)
    {
        Page = (PS4_D3D11_QUERY_PAGE *)Ps4Alloc(sizeof(*Page));
        if (Page == NULL)
            return E_OUTOFMEMORY;

        Hr = Ps4AllocateStandaloneLinear(Dev, PS4_D3D11_PAGE_SIZE, &Page->Allocation, NULL);
        if (SUCCEEDED(Hr))
            Hr = Ps4LockAllocation(Dev, Page->Allocation, FALSE, TRUE, TRUE, FALSE, &Data);
        if (FAILED(Hr))
        {
            if (Page->Allocation == 0)
                Ps4Free(Page);
            else
            {
                Page->Next = Stream->Spare;
                Stream->Spare = Page;
            }
            return Hr;
        }
    }

    if (Data != NULL)
        memset(Data, Stream == &Dev->Occlusion || Stream == &Dev->SoStats ? 0 : 0xff, PS4_D3D11_PAGE_SIZE);
    Ps4UnlockAllocation(Dev, Page->Allocation);
    if (Data == NULL)
    {
        Page->Next = Stream->Spare;
        Stream->Spare = Page;
        return E_FAIL;
    }

    Page->Next = NULL;
    Page->Batch = Dev->CurrentBatch;
    Page->PredicateReadBatch = 0;
    Page->FirstSample = Stream->Samples;
    Page->Count = 0;
    Page->NoPixelShaderSamples = 0U;
    Page->Error = S_OK;
    if (Stream->Tail != NULL)
        Stream->Tail->Next = Page;
    else
        Stream->Head = Page;
    Stream->Tail = Page;
    *OutPage = Page;
    return S_OK;
}

static HRESULT
Ps4RecordQuerySample(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY_STREAM *Stream,
                     PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, BOOL HasPixelShader)
{
    PS4_D3D11_QUERY_PAGE *Page = Stream->Tail;
    const BOOL Pipeline = Stream == &Dev->PipelineStats;
    const BOOL Timestamp = Stream == &Dev->Timestamps;
    const BOOL SoStats = Stream == &Dev->SoStats;
    const UINT ResultBytes = Pipeline ? sizeof(PS4_3D_PIPELINE_RESULT) :
        SoStats ? sizeof(PS4_3D_SO_STATS_RESULT) :
        Timestamp ? PS4_3D_TIMESTAMP_BYTES : sizeof(PS4_3D_OCCLUSION_RESULT);
    UINT Offset;

    /* Overlapping queries share one sample per operation. */
    if (Page == NULL || Page->Batch != Dev->CurrentBatch ||
        Page->FirstSample + Page->Count != Stream->Samples ||
        Page->Count == PS4_D3D11_PAGE_SIZE / ResultBytes)
    {
        HRESULT Hr = Ps4AcquireQueryPage(Dev, Stream, &Page);
        if (FAILED(Hr))
        {
            PS4_D3D11_QUERY *Query;
            for (Query = Stream->Queries; Query != NULL; Query = Query->NextSampleQuery)
                if (Query->Active)
                    Query->SampleError = Hr;
            Ps4SetError(Dev, Hr);
            return Hr;
        }
    }

    if (Pipeline)
    {
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS;
        Offset = FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress);
        if (Cmd->Op == PS4_3D_OP_DRAW && !HasPixelShader)
            Page->NoPixelShaderSamples |= 1U << Page->Count;
    }
    else
    {
        if (SoStats)
        {
            UINT i;

            Cmd->DrawFlags |= PS4_3D_DRAW_SO_STATS;
            Page->SoStreams[Page->Count] = 0;
            for (i = 0; i < PS4_3D_SO_SLOTS; ++i)
                if (Cmd->GsSo.Targets[i].Enabled)
                    Page->SoStreams[Page->Count] |= (UCHAR)(1U << Cmd->GsSo.Streams[i]);
        }
        else if (!Timestamp)
            Cmd->DrawFlags |= PS4_3D_DRAW_OCCLUSION;
        Offset = FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
    }
    Ps4AddPatchAddr(Dev, CmdOff, Offset, Page->Allocation, Page->Count * ResultBytes, TRUE);
    Page->Count++;
    Stream->Samples++;
    return S_OK;
}

static BOOL
Ps4SameDrawSrv(const PS4_D3D11_SRV *A, const PS4_D3D11_SRV *B)
{
    if (A == B)
        return TRUE;

    /* The draw patches one allocation and emits one descriptor for both views. */
    return A != NULL && B != NULL && A->Resource != NULL && A->Resource == B->Resource &&
           !A->IsBuffer && !B->IsBuffer && A->Dimension == B->Dimension &&
           A->DxgiFormat == B->DxgiFormat && A->Ps4Format == B->Ps4Format &&
           A->MostDetailedMip == B->MostDetailedMip && A->MipLevels == B->MipLevels &&
           A->FirstArraySlice == B->FirstArraySlice && A->ArraySize == B->ArraySize &&
           A->Subresource == B->Subresource;
}

static BOOL
Ps4AssignVsBindingSlots(UINT Used, UINT Free, const UINT *Matches, const UINT *Representatives,
                       UINT Count, UINT Bits, UINT *Map)
{
    UINT i, j, Taken = 0;

    *Map = 0;
    /* Matching PS slots are interchangeable; keep unused PS slots for the remainder. */
    for (i = 0; i < Count; ++i)
    {
        if ((Used & (1U << i)) == 0)
            continue;
        for (j = 0; j < Count; ++j)
        {
            if ((Matches[i] & ~Taken & (1U << j)) == 0)
                continue;
            *Map |= j << (Bits * i);
            Taken |= 1U << j;
            Used &= ~(1U << i);
            break;
        }
    }
    for (i = 0; i < Count; ++i)
    {
        if ((Used & (1U << i)) == 0)
            continue;
        for (j = 0; j < Count && (Free & (1U << j)) == 0; ++j)
            ;
        if (j == Count)
            return FALSE;
        *Map |= j << (Bits * i);
        Free &= ~(1U << j);
    }
    for (i = 0; i < Count; ++i)
        if (Representatives[i] < i)
            *Map |= ((*Map >> (Bits * Representatives[i])) & (Count - 1U)) << (Bits * i);
    return TRUE;
}

static BOOL
Ps4BuildVsBindingMap(const PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *Vs,
                     const PS4_D3D11_SHADER_VARIANT *Ps, UINT64 *Options, BOOL *SeparateSrvs)
{
    UINT SrvMatches[PS4_3D_MAX_PS_SRVS] = {0};
    UINT SrvUsed = 0, SrvFree = 0;
    UINT SrvMap, i, j;
    UINT SrvRepresentative[PS4_3D_MAX_PS_SRVS];

    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        UINT VsSlot = Vs->SrvSlots[i];
        const PS4_D3D11_SRV *Srv;
        SrvRepresentative[i] = i;
        if (Ps->SrvSlots[i] == PS4_GCN_UNUSED_BINDING)
            SrvFree |= 1U << i;
        if (VsSlot == PS4_GCN_UNUSED_BINDING)
            continue;
        Srv = Dev->VsSrvs[VsSlot];
        if (Vs->TextureSrvDims[i] != 0)
        {
            for (j = 0; j < i; ++j)
                if ((SrvUsed & (1U << j)) != 0 && Vs->TextureSrvDims[i] == Vs->TextureSrvDims[j] &&
                    Ps4SameDrawSrv(Srv, Dev->VsSrvs[Vs->SrvSlots[j]]))
                    break;
            if (j < i)
            {
                SrvRepresentative[i] = j;
                continue;
            }
        }
        SrvUsed |= 1U << i;
        for (j = 0; j < PS4_3D_MAX_PS_SRVS; ++j)
            if (Ps->SrvSlots[j] != PS4_GCN_UNUSED_BINDING &&
                Ps4SameDrawSrv(Srv, Dev->PsSrvs[Ps->SrvSlots[j]]))
                SrvMatches[i] |= 1U << j;
    }
    *SeparateSrvs = (SrvUsed & ~0xFFU) != 0 ||
        !Ps4AssignVsBindingSlots(SrvUsed, SrvFree & 0xFFU, SrvMatches, SrvRepresentative,
                                 8U, 3, &SrvMap);
    if (*SeparateSrvs && !Dev->HasPrivateVsSrvs)
        return FALSE;

    *Options |= PS4_GCN_COMPILE_VS_BINDING_MAP |
                ((UINT64)(*SeparateSrvs ? 0 : SrvMap) << PS4_GCN_COMPILE_VS_SRV_SHIFT);
    return TRUE;
}

typedef struct _PS4_DRAW_CB
{
    PS4_D3D11_RESOURCE *Resource;
    UINT Offset, Bytes;
} PS4_DRAW_CB;

/* The bindings of the VS and PS arrays of a record, by record slot. */
typedef struct _PS4_DRAW_POOL
{
    PS4_DRAW_CB Cbs[PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS];
    const PS4_D3D11_SAMPLER_STATE *Samplers[2U * PS4_3D_MAX_PS_SAMPLERS];
    PS4_D3D11_SRV *Srvs[PS4_3D_MAX_PS_SRVS];
    UINT CbsUsed, SamplersUsed, SrvsUsed; /* Masks; a used slot may be unbound. */
} PS4_DRAW_POOL;

/* A stage without binding arrays in the record: GS, HS or DS. */
typedef struct _PS4_MAPPED_STAGE
{
    const PS4_D3D11_SHADER_VARIANT *Var;
    PS4_D3D11_RESOURCE *const *ConstantBuffers;
    const UINT *ConstantFirst, *ConstantCount;
    PS4_D3D11_SRV *const *Srvs;
    PS4_D3D11_SAMPLER_STATE *const *Samplers;
} PS4_MAPPED_STAGE;

/* Bindings of a mapped stage that no other stage of the draw already provides,
 * stored under the record slot they occupy. */
typedef struct _PS4_GS_DRAW_BINDINGS
{
    PS4_3D_GS_BINDING_MAP Map;
    PS4_DRAW_CB Cbs[PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS];
    const PS4_D3D11_SAMPLER_STATE *Samplers[2U * PS4_3D_MAX_PS_SAMPLERS];
    PS4_D3D11_SRV *Srvs[PS4_3D_MAX_PS_SRVS];
    BOOL NeedsExt;      /* The record needs sections of the stage: slots 16 and up, and */
    UINT ExtBaseSlots;  /* this mask of slots that found no room in the map. */
} PS4_GS_DRAW_BINDINGS;

static BOOL
Ps4ResolveDrawCb(PS4_D3D11_RESOURCE *const *Buffers, const UINT *First, const UINT *Count,
                 UINT Slot, PS4_DRAW_CB *Out)
{
    ZeroMemory(Out, sizeof(*Out));
    if (Slot == PS4_GCN_UNUSED_BINDING ||
        !Ps4ResolveConstantBufferRange(Buffers[Slot], First[Slot], Count[Slot],
                                       &Out->Offset, &Out->Bytes))
        return FALSE;
    Out->Resource = Buffers[Slot];
    return TRUE;
}

/* The slots that the VS and the PS take. The SRVs of a VS with a private table are
 * not in the shared slots. */
static VOID
Ps4InitDrawPool(const PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *Vs,
                const PS4_D3D11_SHADER_VARIANT *Ps, BOOL PrivateVsSrvs, PS4_DRAW_POOL *Pool)
{
    UINT i, Slot;

    ZeroMemory(Pool, sizeof(*Pool));
    for (i = 0; i < ARRAYSIZE(Pool->Cbs); ++i)
    {
        BOOL Pixel = i >= PS4_3D_MAX_VS_CBS;

        Slot = !Pixel ? Vs->CbSlots[i] :
               Ps ? Ps->CbSlots[i - PS4_3D_MAX_VS_CBS] : PS4_GCN_UNUSED_BINDING;
        Pool->CbsUsed |= (UINT)(Slot != PS4_GCN_UNUSED_BINDING) << i;
        if (Pixel)
            Ps4ResolveDrawCb(Dev->PsConstantBuffers, Dev->PsConstantFirst, Dev->PsConstantCount,
                             Slot, &Pool->Cbs[i]);
        else
            Ps4ResolveDrawCb(Dev->VsConstantBuffers, Dev->VsConstantFirst, Dev->VsConstantCount,
                             Slot, &Pool->Cbs[i]);
    }
    for (i = 0; i < ARRAYSIZE(Pool->Samplers); ++i)
    {
        BOOL Pixel = i >= PS4_3D_MAX_PS_SAMPLERS;

        Slot = !Pixel ? Vs->SamplerSlots[i] :
               Ps ? Ps->SamplerSlots[i - PS4_3D_MAX_PS_SAMPLERS] : PS4_GCN_UNUSED_BINDING;
        if (Slot == PS4_GCN_UNUSED_BINDING)
            continue;
        Pool->SamplersUsed |= 1U << i;
        Pool->Samplers[i] = Pixel ? Dev->PsSamplers[Slot] : Dev->VsSamplers[Slot];
        if (Pool->Samplers[i] == NULL)
            Pool->Samplers[i] = &Dev->DefaultSamplerState;
    }
    for (i = 0; i < ARRAYSIZE(Pool->Srvs); ++i)
    {
        UINT VsSlot = PrivateVsSrvs ? PS4_GCN_UNUSED_BINDING : Vs->SrvSlots[i];
        UINT PsSlot = Ps ? Ps->SrvSlots[i] : PS4_GCN_UNUSED_BINDING;

        Pool->Srvs[i] = VsSlot != PS4_GCN_UNUSED_BINDING ? Dev->VsSrvs[VsSlot] :
                        PsSlot != PS4_GCN_UNUSED_BINDING ? Dev->PsSrvs[PsSlot] : NULL;
        Pool->SrvsUsed |= (UINT)(VsSlot != PS4_GCN_UNUSED_BINDING || PsSlot != PS4_GCN_UNUSED_BINDING) << i;
    }
}

/* The record has no GS, HS or DS binding arrays. Their bindings share the slots
 * that hold the same object, or take slots that no stage reads. */
static BOOL
Ps4PlanMappedStage(const PS4_D3D11_DEVICE *Dev, PS4_DRAW_POOL *Pool, const PS4_MAPPED_STAGE *Stage,
                   PS4_GS_DRAW_BINDINGS *Out)
{
    PS4_DRAW_CB Cb;
    UINT i, j, Slot;

    ZeroMemory(Out, sizeof(*Out));
    FillMemory(&Out->Map, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved), PS4_3D_GS_BINDING_UNUSED);

    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
    {
        if (!Ps4ResolveDrawCb(Stage->ConstantBuffers, Stage->ConstantFirst, Stage->ConstantCount,
                              Stage->Var->CbSlots[i], &Cb))
            continue;
        for (j = 0; j < ARRAYSIZE(Pool->Cbs); ++j)
            if (Pool->Cbs[j].Resource == Cb.Resource && Pool->Cbs[j].Offset == Cb.Offset &&
                Pool->Cbs[j].Bytes == Cb.Bytes)
                break;
        if (j == ARRAYSIZE(Pool->Cbs))
        {
            for (j = 0; j < ARRAYSIZE(Pool->Cbs) && (Pool->CbsUsed & (1U << j)); ++j)
                ;
            if (j == ARRAYSIZE(Pool->Cbs))
                return FALSE;
            Pool->CbsUsed |= 1U << j;
            Pool->Cbs[j] = Out->Cbs[j] = Cb;
        }
        Out->Map.Cbs[i] = (UCHAR)j;
    }
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        const PS4_D3D11_SAMPLER_STATE *Sampler;

        Slot = Stage->Var->SamplerSlots[i];
        if (Slot == PS4_GCN_UNUSED_BINDING)
            continue;
        Sampler = Stage->Samplers[Slot] ? Stage->Samplers[Slot] : &Dev->DefaultSamplerState;
        for (j = 0; j < ARRAYSIZE(Pool->Samplers) && Pool->Samplers[j] != Sampler; ++j)
            ;
        if (j == ARRAYSIZE(Pool->Samplers))
        {
            for (j = 0; j < ARRAYSIZE(Pool->Samplers) && (Pool->SamplersUsed & (1U << j)); ++j)
                ;
            if (j == ARRAYSIZE(Pool->Samplers))
                return FALSE;
            Pool->SamplersUsed |= 1U << j;
            Pool->Samplers[j] = Out->Samplers[j] = Sampler;
        }
        Out->Map.Samplers[i] = (UCHAR)j;
    }

    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        PS4_D3D11_SRV *Srv;

        Slot = Stage->Var->SrvSlots[i];
        Srv = Slot != PS4_GCN_UNUSED_BINDING ? Stage->Srvs[Slot] : NULL;
        if (Srv == NULL)
            continue;
        for (j = 0; j < ARRAYSIZE(Pool->Srvs) && !Ps4SameDrawSrv(Srv, Pool->Srvs[j]); ++j)
            ;
        if (j == ARRAYSIZE(Pool->Srvs))
        {
            for (j = 0; j < ARRAYSIZE(Pool->Srvs) && (Pool->SrvsUsed & (1U << j)); ++j)
                ;
            if (j == ARRAYSIZE(Pool->Srvs))
            {
                Out->ExtBaseSlots |= 1U << i;
                continue;
            }
            Pool->SrvsUsed |= 1U << j;
            Pool->Srvs[j] = Out->Srvs[j] = Srv;
        }
        Out->Map.Srvs[i] = (UCHAR)j;
    }
    Out->NeedsExt = Out->ExtBaseSlots != 0 || Ps4UsesExtSrvSlots(Stage->Var->SrvSlots);
    return TRUE;
}

static BOOL
Ps4PlanGsBindings(const PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *Gs,
                  const PS4_D3D11_SHADER_VARIANT *Vs, const PS4_D3D11_SHADER_VARIANT *Ps,
                  BOOL PrivateVsSrvs, PS4_GS_DRAW_BINDINGS *Out)
{
    const PS4_MAPPED_STAGE Stage = {Gs, Dev->GsConstantBuffers, Dev->GsConstantFirst, Dev->GsConstantCount,
                                    Dev->GsSrvs, Dev->GsSamplers};
    PS4_DRAW_POOL Pool;

    Ps4InitDrawPool(Dev, Vs, Ps, PrivateVsSrvs, &Pool);
    return Ps4PlanMappedStage(Dev, &Pool, &Stage, Out);
}

/* HS, DS and GS of a draw, whose LS and PS are Vs and Ps. Gs is NULL if it reads no
 * descriptors. */
static BOOL
Ps4PlanTessBindings(const PS4_D3D11_DEVICE *Dev, const PS4_D3D11_SHADER_VARIANT *Hs,
                    const PS4_D3D11_SHADER_VARIANT *Ds, const PS4_D3D11_SHADER_VARIANT *Gs,
                    const PS4_D3D11_SHADER_VARIANT *Vs, const PS4_D3D11_SHADER_VARIANT *Ps,
                    BOOL PrivateVsSrvs, PS4_GS_DRAW_BINDINGS Out[3])
{
    const PS4_MAPPED_STAGE Stages[3] = {
        {Hs, Dev->HsConstantBuffers, Dev->HsConstantFirst, Dev->HsConstantCount, Dev->HsSrvs, Dev->HsSamplers},
        {Ds, Dev->DsConstantBuffers, Dev->DsConstantFirst, Dev->DsConstantCount, Dev->DsSrvs, Dev->DsSamplers},
        {Gs, Dev->GsConstantBuffers, Dev->GsConstantFirst, Dev->GsConstantCount, Dev->GsSrvs, Dev->GsSamplers}};
    PS4_DRAW_POOL Pool;

    Ps4InitDrawPool(Dev, Vs, Ps, PrivateVsSrvs, &Pool);
    return Ps4PlanMappedStage(Dev, &Pool, &Stages[0], &Out[0]) &&
           Ps4PlanMappedStage(Dev, &Pool, &Stages[1], &Out[1]) &&
           (Gs == NULL || Ps4PlanMappedStage(Dev, &Pool, &Stages[2], &Out[2]));
}

/* Stream-output records have no version bits for MSAA views. */
static BOOL
Ps4SrvFitsSoRecord(const PS4_D3D11_DEVICE *Dev, PS4_D3D11_SRV *Srv)
{
    PS4_3D_SRV_BINDING Binding;
    UINT Offset = 0;

    ZeroMemory(&Binding, sizeof(Binding));
    return !Ps4FillSrvBinding(Srv, &Binding, &Offset, Dev->HasHardwareResourceMinLod) ||
           (Binding.Flags & PS4_3D_SRV_MSAA_MASK) == 0;
}

/* They have no SRV extension either. */
static BOOL
Ps4GsSrvsFitSoRecord(const PS4_D3D11_DEVICE *Dev, const PS4_GS_DRAW_BINDINGS *Gs)
{
    UINT i;

    if (Gs->NeedsExt)
        return FALSE;
    for (i = 0; i < ARRAYSIZE(Gs->Srvs); ++i)
        if (!Ps4SrvFitsSoRecord(Dev, Gs->Srvs[i]))
            return FALSE;
    return TRUE;
}

static VOID
Ps4EmitDrawCb(PS4_D3D11_DEVICE *Dev, UINT CmdOff, PS4_3D_BUFFER_BINDING *Binding,
              UINT BindingOffset, const PS4_DRAW_CB *Cb)
{
    if (Cb->Resource == NULL)
        return;
    Binding->ByteSize = Cb->Bytes;
    Binding->Stride = 0;
    Ps4AddPatchAddr(Dev, CmdOff, BindingOffset + FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
                    Cb->Resource->hAllocation, Cb->Offset, FALSE);
    Ps4MarkResourceQueued(Dev, Cb->Resource);
}

static VOID
Ps4EmitDrawSrv(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, UINT Slot,
               PS4_D3D11_SRV *Srv)
{
    PS4_3D_SRV_BINDING *Binding = &Cmd->PsSrvs[Slot];
    UINT AllocOff = 0;

    if (!Ps4FillSrvBinding(Srv, Binding, &AllocOff, Dev->HasHardwareResourceMinLod))
        return;
    if ((Binding->Flags & PS4_3D_SRV_FLAG_BC_1D) != 0)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_BC_1D;
    if (Binding->Flags & PS4_3D_SRV_MSAA_MASK)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_SRV;
    Ps4AddPatchAddr(Dev, CmdOff,
                    FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) + Slot * sizeof(PS4_3D_SRV_BINDING) +
                        FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                    Srv->Resource->hAllocation, AllocOff, FALSE);
    Ps4MarkResourceQueued(Dev, Srv->Resource);
}

/* Runs after the VS and PS bindings of the record are complete. The caller stores
 * the map. */
static VOID
Ps4EmitMappedBindings(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff,
                      const PS4_GS_DRAW_BINDINGS *Gs)
{
    UINT i;

    for (i = 0; i < PS4_3D_MAX_VS_CBS; ++i)
        Ps4EmitDrawCb(Dev, CmdOff, &Cmd->VsCbs[i], FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs) +
                      i * sizeof(PS4_3D_BUFFER_BINDING), &Gs->Cbs[i]);
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
        Ps4EmitDrawCb(Dev, CmdOff, &Cmd->PsCbs[i], FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs) +
                      i * sizeof(PS4_3D_BUFFER_BINDING), &Gs->Cbs[PS4_3D_MAX_VS_CBS + i]);
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        if (Gs->Samplers[i])
            Cmd->VsSamplers[i] = Gs->Samplers[i]->Desc;
        if (Gs->Samplers[PS4_3D_MAX_PS_SAMPLERS + i])
            Cmd->PsSamplers[i] = Gs->Samplers[PS4_3D_MAX_PS_SAMPLERS + i]->Desc;
    }
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (Gs->Srvs[i])
            Ps4EmitDrawSrv(Dev, Cmd, CmdOff, i, Gs->Srvs[i]);
}

static VOID
Ps4EmitGsBindings(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff,
                  const PS4_GS_DRAW_BINDINGS *Gs)
{
    Cmd->GsBindings = Gs->Map;
    Ps4EmitMappedBindings(Dev, Cmd, CmdOff, Gs);
}

/* The LS counts as a vertex shader, like everywhere else. */
static BOOL
Ps4TessUsesVolumeMips(const PS4_TESS_PIPELINE *Tess)
{
    return Tess->Hs->UsesVolumeMipLoads || Tess->Ds->UsesVolumeMipLoads;
}

/* The PS4_3D_TESS_*_TABLE flags of the stages that read descriptors. */
static ULONG
Ps4TessTables(const PS4_TESS_PIPELINE *Tess)
{
    return (Ps4VariantUsesDescriptors(Tess->Hs) ? PS4_3D_TESS_HS_TABLE : 0U) |
           (Ps4VariantUsesDescriptors(Tess->Ds) ? PS4_3D_TESS_DS_TABLE : 0U);
}

/* Plan is that of Ps4PlanTessBindings. */
static VOID
Ps4EmitTessBindings(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff, ULONG Tables,
                    const PS4_GS_DRAW_BINDINGS *Plan)
{
    PS4_3D_TESS_DRAW *Draw = Ps4WddmTessMutable(Cmd);

    if (Tables == 0U)
        return;
    Draw->Flags |= Tables;
    if (Tables & PS4_3D_TESS_HS_TABLE)
        Draw->Hs.Bindings = Plan[0].Map;
    if (Tables & PS4_3D_TESS_DS_TABLE)
        Draw->Ds.Bindings = Plan[1].Map;
    Ps4EmitMappedBindings(Dev, Cmd, CmdOff, &Plan[0]);
    Ps4EmitMappedBindings(Dev, Cmd, CmdOff, &Plan[1]);
}

typedef struct _PS4_SEPARATE_DRAW_SRV
{
    PS4_3D_SRV_BINDING Binding;
    PS4_D3D11_RESOURCE *Resource;
    UINT AllocOffset;
} PS4_SEPARATE_DRAW_SRV;

static BOOL
Ps4PrepareSeparateDrawSrvs(const PS4_D3D11_DEVICE *Dev,
                           const PS4_D3D11_SHADER_VARIANT *Var, PS4_D3D11_SRV *const *Views,
                           PS4_SEPARATE_DRAW_SRV Out[PS4_3D_MAX_PS_SRVS])
{
    UINT i;

    ZeroMemory(Out, PS4_3D_MAX_PS_SRVS * sizeof(Out[0]));
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        UINT Slot = Var->SrvSlots[i];
        PS4_D3D11_SRV *Srv = Slot == PS4_GCN_UNUSED_BINDING ? NULL : Views[Slot];
        ULONGLONG Span;

        if (Srv == NULL)
            continue;
        if (!Ps4FillSrvBinding(Srv, &Out[i].Binding, &Out[i].AllocOffset, Dev->HasHardwareResourceMinLod) ||
            (Out[i].AllocOffset & (PS4_D3D11_SURFACE_ALIGN - 1U)) ||
            !Ps4WddmSeparateSrvSpan(&Out[i].Binding, &Span))
            return FALSE;
        Out[i].Resource = Srv->Resource;
    }
    return TRUE;
}

static VOID
Ps4EmitSeparateDrawSrvs(PS4_D3D11_DEVICE *Dev, PS4_WDDM_3D_CMD *Cmd, UINT CmdOff,
                        const PS4_SEPARATE_DRAW_SRV *Vs, const PS4_SEPARATE_DRAW_SRV *Ps)
{
    UINT i;

    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        if (Vs[i].Resource)
        {
            Cmd->VsSrvs[i] = Vs[i].Binding;
            Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_VS_SRV_PATCH_OFFSET(i),
                            Vs[i].Resource->hAllocation, Vs[i].AllocOffset, FALSE);
            Ps4MarkResourceQueued(Dev, Vs[i].Resource);
        }
        if (Ps[i].Resource)
        {
            Cmd->PsSrvs[i] = Ps[i].Binding;
            Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) +
                            i * sizeof(PS4_3D_SRV_BINDING) + FIELD_OFFSET(PS4_3D_SRV_BINDING, Address),
                            Ps[i].Resource->hAllocation, Ps[i].AllocOffset, FALSE);
            Ps4MarkResourceQueued(Dev, Ps[i].Resource);
        }
    }
}

/* The shader needs nothing that only the largest stream-output record carries. */
static BOOL
Ps4VsFitsPlainSoRecord(const PS4_D3D11_SHADER_VARIANT *Var)
{
    UINT i;

    if (Var->VsDistanceMasks || Var->UsesVolumeMipLoads ||
        Var->ParamCount > PS4_3D_MAX_INTERP_PARAMS)
        return FALSE;
    for (i = 0; i < ARRAYSIZE(Var->SrvSlots); ++i)
        if (Var->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            return FALSE;
    for (i = 0; i < ARRAYSIZE(Var->SamplerSlots); ++i)
        if (Var->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
            return FALSE;
    return TRUE;
}

static HRESULT
Ps4ResolveSoVsVariant(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_SHADER *So,
    const PS4_D3D11_ELEMENT_LAYOUT *Layout,
    UINT Slots,
    PS4_D3D11_SHADER_VARIANT **OutVariant)
{
    PS4_D3D11_SHADER_VARIANT *Var = &Dev->SoVariant;
    const PS4_GCN_INPUT_ELEMENT *Elements;
    UINT ElementCount;
    HRESULT Hr;

    if (Dev == NULL || Dev->Vs == NULL || So == NULL || OutVariant == NULL)
        return E_INVALIDARG;
    ElementCount = Layout != NULL && Dev->Vs->HasVertexInputs ? Layout->NumElements : 0U;
    Elements = ElementCount ? Layout->Elements : NULL;
    if (Dev->SoVariantVs != Dev->Vs || Dev->SoVariantSlots != Slots || !Var->Valid ||
        Var->ElementCount != ElementCount ||
        (ElementCount && memcmp(Var->Elements, Elements,
                                ElementCount * sizeof(*Elements))))
    {
        Hr = So->IsSoGeometry
            ? Ps4CompilePointEsVariant(Dev, Dev->Vs, ElementCount ? Layout : NULL, 0, Var)
            : Ps4CompileShaderVariantInternal(
                Dev, Dev->Vs, Elements, ElementCount, 0, 0, FALSE, NULL, So, Slots, Var);
        if (FAILED(Hr))
            return Hr;
        Dev->SoVariantVs = Dev->Vs;
        Dev->SoVariantSlots = Slots;
    }
    *OutVariant = Var;
    return S_OK;
}

/* Whether the vertices of a draw with stream output reach the rasterizer. D3D11 needs a pixel
 * shader or a depth-stencil test for that. A vertex shader has no stream but zero. */
static BOOL
Ps4SoRasterizes(const PS4_D3D11_DEVICE *Dev)
{
    const PS4_D3D11_SHADER *So = Dev->Gs;
    const PS4_D3D11_DEPTH_STENCIL_STATE *Ds = Dev->DepthStencilState ? Dev->DepthStencilState :
                                              &Dev->DefaultDepthStencilState;

    return So != NULL && So->SoEntries != NULL && So->SoRasterizedStream != UINT_MAX &&
           (So->IsSoGeometry || So->SoRasterizedStream == 0) &&
           (Dev->Ps != NULL || (Dev->Dsv != NULL && (Ds->DepthEnable || Ds->StencilEnable)));
}

/* Slots that this draw can write. A declared slot without a buffer, or with one that takes
 * no vertex, counts as a full buffer, which stops every write of its stream. */
static UINT
Ps4SoActiveSlots(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_SHADER *So)
{
    UINT Slots = 0, Full = 0, i;

    for (i = 0; i < So->SoEntryCount; ++i)
    {
        const UINT Slot = So->SoEntries[i].OutputSlot;

        if (Dev->SoTargets[Slot] == NULL || Dev->SoTargets[Slot]->ByteSize < So->SoStrideBytes[Slot])
            Full |= 1U << So->SoEntries[i].Stream;
    }
    for (i = 0; i < So->SoEntryCount; ++i)
        if (!(Full & (1U << So->SoEntries[i].Stream)))
            Slots |= 1U << So->SoEntries[i].OutputSlot;
    return Slots;
}

/* Whether a draw gets a sample for the active queries of a stream. One that cannot have it, or
 * whose kind no console has sampled yet, runs without it, and the queries know that. */
static BOOL
Ps4SampleQuery(PS4_D3D11_QUERY_STREAM *Stream, BOOL Allowed)
{
    if (Stream->ActiveQueries != 0 && !Allowed)
        Stream->Missed++;
    return Stream->ActiveQueries != 0 && Allowed;
}

static HRESULT
Ps4PrepareSoTargets(
    PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_SHADER *So,
    UINT Slots,
    UINT *ActiveCount)
{
    UINT i, j, Active = 0;

    if (Dev == NULL || So == NULL || ActiveCount == NULL)
        return E_INVALIDARG;
    for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
    {
        PS4_D3D11_RESOURCE *Target = Dev->SoTargets[i];
        if (!(Slots & (1U << i)))
            continue;
        /* An append continues at a byte offset, whatever the stride was before. */
        if (Target->IsMapped)
            return E_NOTIMPL;
        for (j = 0; j < i; ++j)
            if (Target == Dev->SoTargets[j] && (Slots & (1U << j)))
                return E_NOTIMPL;
        if (Target->hSoCursor == 0)
        {
            HRESULT Hr = Ps4AllocateStandaloneLinear(
                Dev, sizeof(ULONG), &Target->hSoCursor, NULL);
            if (FAILED(Hr))
                return Hr;
        }
        ++Active;
    }
    *ActiveCount = Active;
    return S_OK;
}

static HRESULT
Ps4SelectSoCommandVersion(
    const PS4_D3D11_DEVICE *Dev,
    const PS4_D3D11_SHADER *So,
    BOOL Multi,
    BOOL PlainPoints,
    ULONG *Version,
    BOOL *Full)
{
    UINT i;
    BOOL NeedsFull;

    if (Dev == NULL || So == NULL || Version == NULL || Full == NULL)
        return E_INVALIDARG;
    NeedsFull = So->IsSoGeometry || !PlainPoints;
    for (i = 0; i < So->SoEntryCount; ++i)
        if (So->SoEntries[i].Stream != 0)
            NeedsFull = TRUE;
    if (NeedsFull)
    {
        if (!Dev->HasPrivateSoSlots || (So->IsSoGeometry && !Dev->HasPrivateGsSo))
            return E_NOTIMPL;
        *Version = PS4_WDDM_3D_CMD_VERSION_GS_SO;
        *Full = TRUE;
        return S_OK;
    }
    if (Multi && !Dev->HasPrivateSoSlots)
        return E_NOTIMPL;
    *Version = Multi ? PS4_WDDM_3D_CMD_VERSION_SO_SLOTS :
                       PS4_WDDM_3D_CMD_VERSION_SO;
    *Full = FALSE;
    return S_OK;
}

/* Stream output without rasterization; bound targets and occlusion queries see nothing. */
static HRESULT
Ps4QueueSoDraw(PS4_D3D11_DEVICE *Dev, BOOL Indexed, UINT Count, UINT InstanceCount,
               UINT Start, INT BaseVertex, UINT StartInstance,
               PS4_D3D11_RESOURCE *IndirectBuf, UINT IndirectOffset)
{
    PS4_D3D11_VERTEX_STREAM Streams[PS4_3D_MAX_WDDM_VBS] = {0};
    PS4_D3D11_ELEMENT_LAYOUT Remapped;
    const PS4_D3D11_ELEMENT_LAYOUT *Layout;
    PS4_D3D11_SHADER *So = Dev->Gs;
    PS4_WDDM_3D_CMD *Cmd;
    PS4_D3D11_SHADER_VARIANT *Var;
    const PS4_D3D11_SHADER_VARIANT *ExportVar; /* The program that writes the buffers. */
    UINT i, j, CmdOff, Active = 0, PatchCount, Slots, ScratchBytes;
    ULONG RingBytes = 0;
    BOOL Geometry = FALSE, Full = FALSE;
    BOOL Multi = FALSE, GsDescriptors;
    BOOL TakePipelineStats;
    const BOOL Tess = Dev->Hs != NULL; /* The DS takes the place of the VS, which is the LS. */
    PS4_TESS_PIPELINE TessPipeline;
    ULONG TessTables = 0;
    PS4_GS_DRAW_BINDINGS Bindings[3]; /* GS, or HS, DS and GS. */
    const PS4_GS_DRAW_BINDINGS *GsBindings = &Bindings[Tess ? 2 : 0];
    ULONG LayoutVersion;
    HRESULT Hr;

    if (FAILED(Dev->SoWriteError))
        return Dev->SoWriteError;
    if (!So || !So->SoEntries)
        return E_NOTIMPL;
    if (!Dev->Vs)
        return S_OK;
    Geometry = So->IsSoGeometry;
    Slots = Ps4SoActiveSlots(Dev, So);
    if (!Slots || (!IndirectBuf && (!Count || !InstanceCount)))
        return S_OK;
    if (IndirectBuf && !Dev->HasPrivateGsSo)
        return E_NOTIMPL;
    /* The other half of a draw in two records counts for the statistics. */
    TakePipelineStats = !Dev->SoHalfDraw &&
        Ps4SampleQuery(&Dev->PipelineStats, Dev->HasExperimentalQuerySamples && Dev->HasPrivateGsSo);
    for (i = 1; i < PS4_GCN_SO_SLOTS; ++i)
        if (So->SoStrideBytes[i])
            Multi = TRUE;
    if (Tess)
    {
        if (!Dev->HasPrivateGsSo ||
            (Geometry && !Ps4WddmGeometryGsTopologyValid(So->PointGsLayout.InputVertices, Ps4TessTopology(Dev->Hs))))
            return E_NOTIMPL;
        LayoutVersion = PS4_WDDM_3D_CMD_VERSION_TESS_SO;
        Full = TRUE;
    }
    else
    {
        Hr = Ps4SelectSoCommandVersion(
            Dev, So, Multi,
            Ps4TranslateTopology(Dev->Topology) == PS4_3D_TOPO_POINTLIST &&
                !IndirectBuf && !Indexed && InstanceCount == 1U && !StartInstance &&
                !Dev->Vs->SoNeedsFullRecord &&
                !Dev->SoStats.ActiveQueries && !TakePipelineStats, /* Only v15 records take statistics. */
            &LayoutVersion, &Full);
        if (FAILED(Hr))
            return Hr;
    }
    if (So->SoEntries && Full)
        for (j = 0; j < So->SoEntryCount; ++j)
            if (So->SoEntries[j].Stream != 0 && !Geometry)
                return E_NOTIMPL;
    Hr = Ps4ResolveVertexStreams(Dev, &Layout, &Remapped, Streams);
    if (FAILED(Hr))
        return Hr;
    for (i = 0; i < PS4_3D_MAX_WDDM_VBS; ++i)
        for (j = 0; j < PS4_GCN_SO_SLOTS; ++j)
            if ((Slots & (1U << j)) && Streams[i].Resource == Dev->SoTargets[j])
                return E_INVALIDARG;
    if (Indexed && (!Dev->IndexBuffer || !Dev->IndexBuffer->hAllocation ||
                    Dev->IndexOffset >= Dev->IndexBuffer->ByteSize))
        return E_INVALIDARG;

    GsDescriptors = Geometry && Ps4VariantUsesDescriptors(&So->DefaultVariant);
    if (Tess)
    {
        Hr = Ps4ResolveTessPipeline(Dev, Layout, So, 0U, &TessPipeline);
        if (SUCCEEDED(Hr))
            Hr = Ps4EnsureTessRing(Dev);
        if (FAILED(Hr))
            return Hr;
        Var = TessPipeline.Ls;
        TessTables = Ps4TessTables(&TessPipeline);
        if (Ps4TessUsesVolumeMips(&TessPipeline) ||
            !Ps4PlanTessBindings(Dev, TessPipeline.Hs, TessPipeline.Ds, GsDescriptors ? &So->DefaultVariant : NULL,
                                 Var, NULL, FALSE, Bindings) ||
            !Ps4GsSrvsFitSoRecord(Dev, &Bindings[0]) || !Ps4GsSrvsFitSoRecord(Dev, &Bindings[1]))
            return E_NOTIMPL;
    }
    else
    {
        /* Only a slot 0 record has the single-descriptor shader ABI. */
        Hr = Ps4ResolveSoVsVariant(Dev, So, Layout, Multi || Full ? PS4_GCN_SO_SLOTS : 1U, &Var);
        if (FAILED(Hr))
            return Hr;
        if (!Full && !Ps4VsFitsPlainSoRecord(Var))
        {
            Dev->Vs->SoNeedsFullRecord = TRUE;
            return Ps4QueueSoDraw(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                                  IndirectBuf, IndirectOffset);
        }
        if (GsDescriptors &&
            !Ps4PlanGsBindings(Dev, &So->DefaultVariant, Var, NULL, FALSE, &Bindings[0]))
            return E_NOTIMPL;
    }
    if (GsDescriptors && (!Dev->HasPrivateGeometryGs || !Ps4GsSrvsFitSoRecord(Dev, GsBindings)))
        return E_NOTIMPL;
    ExportVar = Geometry ? &So->GsCopyVsVariant : Tess ? TessPipeline.Ds : Var;
    if (Var->UsesVolumeMipLoads || Ps4UsesExtSrvSlots(Var->SrvSlots))
        return E_NOTIMPL;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (Var->SrvSlots[i] != PS4_GCN_UNUSED_BINDING &&
            !Ps4SrvFitsSoRecord(Dev, Dev->VsSrvs[Var->SrvSlots[i]]))
            return E_NOTIMPL;
    if (Geometry)
    {
        Hr = Ps4EnsurePointGsRing(Dev, &So->PointGsLayout, &RingBytes);
        if (FAILED(Hr))
            return Hr;
    }
    ScratchBytes = Ps4ScratchWaveBytes(0U, Var);
    if (Tess)
        ScratchBytes = Ps4ScratchWaveBytes(Ps4ScratchWaveBytes(ScratchBytes, TessPipeline.Hs), TessPipeline.Ds);
    if (Geometry)
        ScratchBytes = Ps4ScratchWaveBytes(ScratchBytes, &So->DefaultVariant);
    Hr = Ps4EnsureScratchRing(Dev, ScratchBytes);
    if (FAILED(Hr))
        return Hr;
    Hr = Ps4PrepareSoTargets(Dev, So, Slots, &Active);
    if (FAILED(Hr))
        return Hr;
    PatchCount = 1 + PS4_3D_MAX_WDDM_VBS + PS4_3D_MAX_VS_CBS + Active * 2 + (Geometry ? 3 : 0) +
                 (Tess ? 3 : 0) + (ScratchBytes != 0U ? 1 : 0) +
                 PS4_3D_MAX_PS_SRVS +
                 (GsDescriptors || TessTables ? PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS : 0) +
                 (Indexed ? 1 : 0) + (IndirectBuf ? 1 : 0) + (Dev->SoStats.ActiveQueries ? 1 : 0) +
                 (TakePipelineStats ? 1 : 0);
    if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd) + Ps4ExtSectionBytes(ScratchBytes != 0U, 0U),
                               PatchCount, PatchCount))
        return E_FAIL;

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_DRAW);
    Cmd->Version = LayoutVersion |
                   PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    Cmd->Topology = Tess ? PS4_3D_TOPO_PATCHLIST : Ps4TranslateTopology(Dev->Topology);
    if (PS4_3D_TOPO_IS_ADJACENCY(Cmd->Topology))
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_ADJACENCY;
    Cmd->VertexOrIndexCount = Count;
    Cmd->InstanceCount = InstanceCount;
    Cmd->StartVertexOrIndex = Start;
    Cmd->BaseVertexLocation = BaseVertex;
    Cmd->StartInstanceLocation = StartInstance;
    if (Indexed)
    {
        Cmd->DrawFlags |= PS4_3D_DRAW_INDEXED;
        if (Dev->IndexFormat == DXGI_FORMAT_R32_UINT)
            Cmd->DrawFlags |= PS4_3D_DRAW_INDEX_32BIT;
    }
    if (Var->UsesInstanceId || StartInstance || InstanceCount > 1U || IndirectBuf)
        Cmd->DrawFlags |= PS4_3D_DRAW_VS_INSTANCED;
    if (IndirectBuf)
    {
        Cmd->DrawFlags |= PS4_3D_DRAW_INDIRECT;
        Cmd->IndirectBufferByteSize = Indexed ? 20UL : 16UL;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress),
                        IndirectBuf->hAllocation, IndirectOffset, FALSE);
        Ps4MarkResourceQueued(Dev, IndirectBuf);
    }
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->Vs.CodeSizeBytes = Var->CodeSizeBytes;
    Cmd->Vs.PgmRsrc1 = Var->PgmRsrc1;
    Cmd->Vs.PgmRsrc2 = Var->PgmRsrc2;
    /* The hardware needs to know every export, although none reaches the rasterizer. */
    Cmd->Vs.ParamCount = ExportVar->ParamCount;
    if (Cmd->Vs.ParamCount > PS4_3D_MAX_INTERP_PARAMS)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP;
    if (ExportVar->VsDistanceMasks)
    {
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES;
        Cmd->Vs.VsDistanceMasks = ExportVar->VsDistanceMasks;
    }
    if (Tess)
        Ps4EmitTessStages(Dev, Cmd, CmdOff, &TessPipeline);
    for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
    {
        PS4_D3D11_RESOURCE *Target = Dev->SoTargets[i];
        PS4_3D_SO_TARGET *Record;
        if (!(Slots & (1U << i)))
            continue;
        Record = Full ? &Cmd->GsSo.Targets[i] :
                 Multi ? &Cmd->SoSlots[i] : (PS4_3D_SO_TARGET *)&Cmd->So;
        Record->BufferBytes = Target->ByteSize;
        Record->StrideBytes = So->SoStrideBytes[i];
        Record->OffsetBytes = Dev->SoOffsetBytes[i];
        Record->Enabled = 1;
        Ps4AddPatchAddr(Dev, CmdOff,
            Full ? PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i) :
            Multi ? PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) : PS4_3D_SO_BUFFER_PATCH_OFFSET,
            Target->hAllocation, 0, TRUE);
        Ps4AddPatchAddr(Dev, CmdOff,
            Full ? PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i) :
            Multi ? PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i) : PS4_3D_SO_CURSOR_PATCH_OFFSET,
            Target->hSoCursor, 0, TRUE);
        Ps4MarkResourceQueued(Dev, Target);
        if (Full)
        {
            UINT e;
            for (e = 0; e < So->SoEntryCount; ++e)
                if (So->SoEntries[e].OutputSlot == i)
                    Cmd->GsSo.Streams[i] = So->SoEntries[e].Stream;
        }
    }
    if (Full)
    {
        Cmd->GsSo.RasterizedStream = UINT_MAX;
        Cmd->GsSo.GeometryPresent = Geometry;
        if (Geometry)
        {
            Cmd->GsSo.Geometry.Gs.CodeSizeBytes = So->DefaultVariant.CodeSizeBytes;
            Cmd->GsSo.Geometry.Gs.PgmRsrc1 = So->DefaultVariant.PgmRsrc1;
            Cmd->GsSo.Geometry.Gs.PgmRsrc2 = So->DefaultVariant.PgmRsrc2;
            Cmd->GsSo.Geometry.GsCopyVs.CodeSizeBytes = So->GsCopyVsVariant.CodeSizeBytes;
            Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc1 = So->GsCopyVsVariant.PgmRsrc1;
            Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc2 = So->GsCopyVsVariant.PgmRsrc2;
            Cmd->GsSo.Geometry.RingBytes = RingBytes;
            Cmd->GsSo.Geometry.EsItemDwords = So->PointGsLayout.EsItemDwords;
            Cmd->GsSo.Geometry.GsVertexDwords = So->PointGsLayout.GsVertexDwords;
            Cmd->GsSo.Geometry.MaxVertices = So->PointGsLayout.MaxVertices;
            Cmd->GsSo.Geometry.OutputPrimitive = So->PointGsLayout.OutputPrimitive;
            Cmd->GsSo.Geometry.InputVertices = So->PointGsLayout.InputVertices;
            Cmd->GsSo.Geometry.Instances = So->PointGsLayout.Instances;
            Ps4AddPatchAddr(Dev, CmdOff,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress),
                So->DefaultVariant.hCodeAllocation, 0, FALSE);
            Ps4AddPatchAddr(Dev, CmdOff,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.GsCopyVs.CodeAddress),
                So->GsCopyVsVariant.hCodeAllocation, 0, FALSE);
            Ps4AddPatchAddr(Dev, CmdOff,
                FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress),
                Dev->hPointGsRing, 0, TRUE);
            So->DefaultVariant.LastQueuedBatch = Dev->CurrentBatch;
            So->GsCopyVsVariant.LastQueuedBatch = Dev->CurrentBatch;
            Dev->PointGsRingBatch = Dev->CurrentBatch;
        }
    }
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress), Var->hCodeAllocation, 0, FALSE);
    Var->LastQueuedBatch = Dev->CurrentBatch;
    for (i = 0; i < PS4_3D_MAX_WDDM_VBS; ++i)
    {
        const PS4_D3D11_VERTEX_STREAM *Stream = &Streams[i];
        PS4_D3D11_RESOURCE *Vb = Stream->Resource;
        if (Vb && Vb->hAllocation && Stream->Offset < Vb->ByteSize)
        {
            PS4_3D_BUFFER_BINDING *Binding = Ps4WddmVbMutable(Cmd, i);
            Binding->ByteSize = Vb->ByteSize - Stream->Offset;
            Binding->Stride = Stream->Stride;
            if (i >= PS4_3D_MAX_VBS)
                Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
            Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_VB_PATCH_OFFSET(i) +
                FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
                Vb->hAllocation, Stream->Offset, FALSE);
            Ps4MarkResourceQueued(Dev, Vb);
        }
    }
    for (i = 0; i < PS4_3D_MAX_VS_CBS; ++i)
    {
        PS4_DRAW_CB Cb;

        Ps4ResolveDrawCb(Dev->VsConstantBuffers, Dev->VsConstantFirst, Dev->VsConstantCount,
                         Var->CbSlots[i], &Cb);
        Ps4EmitDrawCb(Dev, CmdOff, &Cmd->VsCbs[i], FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs) +
                      i * sizeof(PS4_3D_BUFFER_BINDING), &Cb);
    }
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (Var->SrvSlots[i] != PS4_GCN_UNUSED_BINDING)
            Ps4EmitDrawSrv(Dev, Cmd, CmdOff, i, Dev->VsSrvs[Var->SrvSlots[i]]);
    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
        if (Var->SamplerSlots[i] != PS4_GCN_UNUSED_BINDING)
        {
            const PS4_D3D11_SAMPLER_STATE *Sampler = Dev->VsSamplers[Var->SamplerSlots[i]];

            Cmd->VsSamplers[i] = Sampler ? Sampler->Desc : Dev->DefaultSamplerState.Desc;
        }
    if (GsDescriptors)
        Ps4EmitGsBindings(Dev, Cmd, CmdOff, GsBindings);
    if (Tess)
        Ps4EmitTessBindings(Dev, Cmd, CmdOff, TessTables, Bindings);
    if (Indexed)
    {
        Cmd->IndexBufferByteSize = Dev->IndexBuffer->ByteSize - Dev->IndexOffset;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress),
                        Dev->IndexBuffer->hAllocation, Dev->IndexOffset, FALSE);
        Ps4MarkResourceQueued(Dev, Dev->IndexBuffer);
    }
    for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
    {
        PS4_D3D11_RESOURCE *Target = Dev->SoTargets[i];
        if (!(Slots & (1U << i)))
            continue;
        Target->SoStrideBytes = So->SoStrideBytes[i];
        Dev->SoOffsetBytes[i] = UINT_MAX;
    }
    if (Dev->SoStats.ActiveQueries)
        Ps4RecordQuerySample(Dev, &Dev->SoStats, Cmd, CmdOff, FALSE);
    if (TakePipelineStats)
        Ps4RecordQuerySample(Dev, &Dev->PipelineStats, Cmd, CmdOff, FALSE);
    Ps4EmitScratchRing(Dev, Cmd, CmdOff, ScratchBytes);
    Dev->SoBatchQueued = TRUE;
    Dev->CommandOffset += Cmd->Size;
    return S_OK;
}

static BOOL
Ps4DrawMayBeElided(
    BOOL NoAttachments,
    BOOL TakesOcclusion,
    BOOL TakesPipelineStats,
    BOOL UsesPixelUavs,
    BOOL HasRasterizedSo)
{
    return NoAttachments && !TakesOcclusion && !TakesPipelineStats &&
           !UsesPixelUavs && !HasRasterizedSo;
}

/* Rows from one slice of a level to the next. */
static UINT
Ps4LayerRows(const PS4_D3D11_RESOURCE *Res, const PS4_D3D11_SUBRESOURCE *Sub)
{
    return Res->NativeMips || Res->NativeDepth ? Sub->SlicePitch / Sub->RowPitch : Sub->Height;
}

static UINT
Ps4ViewSliceCount(const PS4_D3D11_RESOURCE *Res, UINT FirstArraySlice, UINT ArraySize, UINT WSize)
{
    if (Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D)
        return max(WSize, 1U);
    if (FirstArraySlice >= Res->ArraySize)
        return 1U;
    return max(min(ArraySize, Res->ArraySize - FirstArraySlice), 1U);
}

/* Slices a draw can reach through a view, or 0 if the array layout has padding
 * that the CB/DB slice registers cannot describe. */
static UINT
Ps4ViewLayers(
    const PS4_D3D11_RESOURCE *Res,
    const PS4_D3D11_SUBRESOURCE *Sub,
    UINT FirstArraySlice,
    UINT ArraySize,
    UINT WSize,
    BOOL Depth)
{
    const UINT Layers = Ps4ViewSliceCount(Res, FirstArraySlice, ArraySize, WSize);

    if (Layers <= 1U)
        return 1U;
    if (Res->MsaaSamples || Sub->StencilOffset || Sub->SlicePitch != Ps4WddmLayerBytes(Sub->RowPitch, Ps4LayerRows(Res, Sub), Depth))
        return 0U;
    return min(Layers, PS4_3D_MAX_LAYERS);
}

/* How many records a draw with a GS that selects layers needs: one for each layer if a target
 * cannot be bound with several, as with samples or a stencil plane, otherwise 0. Only targets
 * with samples need HasMsaaTargets, which Direct3D 10 devices do not have by default. */
static UINT
Ps4SlicePasses(const PS4_D3D11_DEVICE *Dev)
{
    const PS4_D3D11_DSV *Dsv = Dev->Dsv;
    UINT Slices = UINT_MAX, i;
    BOOL Split = FALSE;

    if (Dev->Gs == NULL || !Dev->Gs->IsSupportedStage ||
        Dev->Gs->SoEntries != NULL ||
        !(Dev->Gs->PointGsLayout.OutputFlags & PS4_GCN_GS_WRITES_LAYER))
        return 0;
    for (i = 0; i < Dev->NumRtvs; ++i)
    {
        const PS4_D3D11_RTV *View = Dev->Rtvs[i];

        if (View == NULL)
            continue;
        if (View->Resource == NULL || View->Subresource >= View->Resource->SubresourceCount ||
            (View->Resource->MsaaSamples && !Dev->HasMsaaTargets))
            return 0;
        Slices = min(Slices, Ps4ViewSliceCount(View->Resource, View->FirstArraySlice, View->ArraySize, View->WSize));
        Split |= Ps4ViewLayers(View->Resource, &View->Resource->Subresources[View->Subresource],
                               View->FirstArraySlice, View->ArraySize, View->WSize, FALSE) == 0U;
    }
    if (Dsv != NULL && Dsv->Resource != NULL && Dsv->Subresource < Dsv->Resource->SubresourceCount)
    {
        if (Dsv->Resource->MsaaSamples && !Dev->HasMsaaTargets)
            return 0;
        Slices = min(Slices, Ps4ViewSliceCount(Dsv->Resource, Dsv->FirstArraySlice, Dsv->ArraySize, 1U));
        Split |= Ps4ViewLayers(Dsv->Resource, &Dsv->Resource->Subresources[Dsv->Subresource],
                               Dsv->FirstArraySlice, Dsv->ArraySize, 1U, TRUE) == 0U;
    }
    return Split ? Slices : 0;
}

/* Pixels a viewport slot can cover; empty for a slot without viewport or scissor. */
static VOID
Ps4ViewportScissor(
    const PS4_D3D11_DEVICE *Dev,
    BOOL ScissorEnable,
    UINT Slot,
    LONG FullWidth,
    LONG FullHeight,
    D3D10_DDI_RECT *Rect)
{
    const D3D10_DDI_VIEWPORT *Vp = &Dev->Viewports[Slot];

    ZeroMemory(Rect, sizeof(*Rect));
    /* No viewport covers no pixels, even when scissoring is disabled. */
    if (Slot >= Dev->NumViewports || (ScissorEnable && Slot >= Dev->NumScissors))
        return;
    if (ScissorEnable)
        *Rect = Dev->ScissorRects[Slot];
    else
    {
        Rect->right = FullWidth;
        Rect->bottom = FullHeight;
    }
    /* D3D11.3 spec §15.7: floor each viewport edge, not its origin and size. */
    Rect->left = max(Rect->left, (LONG)max(0.0f, Vp->TopLeftX));
    Rect->top = max(Rect->top, (LONG)max(0.0f, Vp->TopLeftY));
    Rect->right = min(Rect->right, (LONG)max(0.0f, Vp->TopLeftX + Vp->Width));
    Rect->bottom = min(Rect->bottom, (LONG)max(0.0f, Vp->TopLeftY + Vp->Height));
}

/* One record for the whole draw. */
static VOID
Ps4EmitDrawRecord(
    PS4_D3D11_DEVICE *Dev,
    BOOL Indexed,
    UINT VertexOrIndexCount,
    UINT InstanceCount,
    UINT StartVertexOrIndex,
    INT BaseVertexLocation,
    UINT StartInstanceLocation,
    PS4_D3D11_RESOURCE *IndirectBuf,
    UINT IndirectOffset)
{
    PS4_D3D11_SHADER_VARIANT *VsVar;
    PS4_D3D11_SHADER_VARIANT *PsVar = NULL;
    ULONG PsInputControls[PS4_GCN_MAX_INTERP_PARAMS];
    UINT PsInputCount = 0;
    PS4_D3D11_VERTEX_STREAM Streams[PS4_3D_MAX_WDDM_VBS] = {0};
    PS4_D3D11_ELEMENT_LAYOUT RemappedLayout;
    const PS4_D3D11_ELEMENT_LAYOUT *Layout;
    const PS4_D3D11_BLEND_STATE *BlendState;
    PS4_3D_RTV_BINDING Rtvs[PS4_D3D11_MAX_RTVS] = {0};
    UINT RtvOffsets[PS4_D3D11_MAX_RTVS];
    UINT BoundRtvs = 0, Exports = 0, Fp16 = 0, Samples = 0, DepthSamples = 0;
    BOOL Center = FALSE;
    UINT64 IntegerExports = 0;
    const PS4_D3D11_DEPTH_STENCIL_STATE *Ds;
    const PS4_D3D11_RASTERIZER_STATE *Rs;
    PS4_D3D11_DSV *Dsv;
    BOOL HasRtv;
    BOOL HasDsv;
    BOOL NoAttachments;
    BOOL TakeOcclusion;
    BOOL TakePipelineStats;
    BOOL TakeSoStats;
    BOOL DualSourceBlend;
    BOOL Mrt;
    BOOL UsesVolumeMipLoads = FALSE;
    BOOL PointGs = FALSE;
    BOOL RasterizedSo = FALSE;
    BOOL GsSo = FALSE;
    BOOL Tess;
    PS4_TESS_PIPELINE TessPipeline;
    const PS4_D3D11_SHADER_VARIANT *ExportVar; /* The program whose exports reach the rasterizer. */
    BOOL SeparateSrvs = FALSE;
    BOOL PrivateVsSrvs; /* The VS has its own table, which VS sections fill. */
    PS4_D3D11_VERTEX_STREAM SpilledVbs[PS4_3D_EXTENDED_VBS]; /* In the private table of the VS. */
    UINT SpilledVbCount = 0;
    BOOL GsDescriptors = FALSE;
    ULONG TessTables = 0; /* PS4_3D_TESS_*_TABLE */
    PS4_GS_DRAW_BINDINGS MappedBindings[3]; /* GS, or HS, DS and GS. */
    const PS4_GS_DRAW_BINDINGS *GsBindings;
    PS4_EXT_SRVS ExtSrvs[5] = {{0}}; /* VS, PS, then the mapped stages. */
    UINT ExtBytes, ExtBindings, ScratchBytes;
    UINT PsUavMask = 0, FirstPsUav = 0, PsUavCount = 0, PsCounterCount = 0;
    PS4_3D_SRV_BINDING PsUavBindings[PS4_3D_MAX_CS_UAVS]; /* Only set with PsUavMask. */
    UINT PsUavOffsets[PS4_3D_MAX_CS_UAVS];
    PS4_SEPARATE_DRAW_SRV SplitVs[PS4_3D_MAX_VS_SRVS], SplitPs[PS4_3D_MAX_PS_SRVS]; /* Only set with SeparateSrvs. */
    BOOL IsIndirect = (IndirectBuf != NULL);
    BOOL DrawAuto = (Dev != NULL && Dev->DrawAutoSource != NULL);
    UINT QueryPatch, MaxDrawBindings;
    ULONG PointGsRingBytes = 0;
    PS4_D3D11_QUERY *Predicate;
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;
    ULONG DrawFlags = 0;
    ULONG Topology, RasterTopology;
    UINT64 VsOptions = 0;
    UINT TargetW = 0, TargetH = 0;
    UINT ActiveSoTargets = 0, SoSlots = 0;
    UINT Layers = 1;
    const UINT Slice = Dev != NULL && Dev->SlicePass != 0 ? Dev->SlicePass - 1U : 0U;
    UINT DsvSubresource = 0;
    PS4_D3D11_SHADER_VARIANT *GsCopyVar = NULL;
    BOOL ViewportArray = FALSE;
    D3D10_DDI_RECT Scissor;
    UINT i;
    HRESULT Hr;

    if (Dev == NULL)
        return;
    if (!IsIndirect && (VertexOrIndexCount == 0 || InstanceCount == 0))
        return;
    if (((Dev->Hs == NULL) != (Dev->Ds == NULL)) ||
        (Dev->Hs != NULL && (!Dev->Hs->IsSupportedStage ||
                             !Dev->Ds->IsSupportedStage ||
                             !Ps4GcnTessStagesMatch(&Dev->Hs->AdvancedInfo,
                                                    &Dev->Ds->AdvancedInfo))))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Tess = Dev->Hs != NULL;
    GsBindings = &MappedBindings[Tess ? 2 : 0];
    Hr = Tess ? Ps4PrepareTessDraw(Dev, &VertexOrIndexCount) :
                (Ps4PatchControlPoints(Dev->Topology) != 0U ? E_INVALIDARG : S_OK);
    if (FAILED(Hr))
    {
        Ps4SetError(Dev, Hr);
        return;
    }
    if (Tess && !IsIndirect && VertexOrIndexCount == 0U)
        return;
    RasterizedSo = !Dev->SoHalfDraw && Ps4SoRasterizes(Dev);
    if (RasterizedSo)
        SoSlots = Ps4SoActiveSlots(Dev, Dev->Gs);
    GsSo = SoSlots != 0;
    PointGs = Dev->Gs != NULL && Dev->Gs->IsSupportedStage &&
              (Dev->Gs->SoEntries == NULL || RasterizedSo) && Dev->HasPrivatePointGs;
    GsDescriptors = PointGs && (Dev->Gs->SoEntries == NULL || Dev->Gs->IsSoGeometry) &&
                    Ps4VariantUsesDescriptors(&Dev->Gs->DefaultVariant);
    if (PointGs && (Dev->Gs->PointGsLayout.InputVertices > 1U ||
                    Dev->Gs->PointGsLayout.Instances > 1U || GsDescriptors) &&
        !Dev->HasPrivateGeometryGs)
        PointGs = FALSE;
    if (Dev->Gs != NULL && Dev->Gs->IsSupportedStage &&
        (Dev->Gs->SoEntries == NULL || RasterizedSo) && !PointGs)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (IsIndirect)
    {
        UINT ReqBytes = Indexed ? 20U : 16U;
        if (IndirectBuf->hAllocation == 0 ||
            (IndirectOffset & 3U) != 0U ||
            IndirectOffset >= IndirectBuf->TotalAllocBytes ||
            IndirectOffset + ReqBytes > IndirectBuf->ByteSize)
        {
            return;
        }
    }
    /* The records of stream output and DrawAuto take no predicate. */
    if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredication && !DrawAuto &&
                                 !(Dev->Gs != NULL && Dev->Gs->SoEntries != NULL)))
        return;
    if (Dev->Gs != NULL && Dev->Gs->SoEntries != NULL)
    {
        if (!RasterizedSo)
        {
            BOOL AnyTarget = FALSE;
            for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
                AnyTarget |= Dev->SoTargets[i] != NULL;
            if (!AnyTarget)
                return;
            Hr = Ps4QueueSoDraw(Dev, Indexed, VertexOrIndexCount, InstanceCount,
                                StartVertexOrIndex, BaseVertexLocation, StartInstanceLocation,
                                IndirectBuf, IndirectOffset);
            Ps4SetError(Dev, Hr);
            return;
        }
        if (Dev->Vs != NULL && (!GsSo || !Dev->HasPrivateGsSo))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
    }
    if (Dev->Vs == NULL)
        return;
    if (Indexed && (Dev->IndexBuffer == NULL || Dev->IndexBuffer->hAllocation == 0))
        return;

    BlendState = Dev->BlendState ? Dev->BlendState : &Dev->DefaultBlendState;
    for (i = 0; i < Dev->NumRtvs; ++i)
    {
        const PS4_D3D11_RTV *View = Dev->Rtvs[i];
        const PS4_D3D11_BLEND_TARGET *Blend = &BlendState->Targets[i];
        const PS4_D3D11_RESOURCE *Res;
        const PS4_D3D11_SUBRESOURCE *Sub;
        PS4_3D_RTV_BINDING *Rtv = &Rtvs[i];
        ULONGLONG Offset;
        UINT Bpp, Subresource;

        if (View == NULL)
            continue;
        Res = View->Resource;
        Subresource = View->Subresource;
        if (Res != NULL && Res->Dimension != D3D10DDIRESOURCE_TEXTURE3D)
            Subresource += Slice * Res->MipLevels;
        if (Res == NULL || Res->hAllocation == 0 || Subresource >= Res->SubresourceCount)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (Res->MsaaSamples)
        {
            if (((BoundRtvs || i != 0U || View->ArraySize > 1U) && !Dev->HasMsaaTargets) ||
                (BlendState->AlphaToCoverage && !Dev->HasExperimentalMsaaCoverage))
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
        }
        if (BoundRtvs && (Samples != Res->MsaaSamples || Center != Res->MsaaCenter))
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        Samples = Res->MsaaSamples;
        Center = Res->MsaaCenter;
        Sub = &Res->Subresources[Subresource];
        Bpp = (View->DxgiFormat != DXGI_FORMAT_UNKNOWN) ?
              Ps4DxgiFormatBpp(View->DxgiFormat) : Res->BytesPerPixel;
        Offset = (ULONGLONG)Sub->Offset + (ULONGLONG)(View->FirstW +
                 (Res->Dimension == D3D10DDIRESOURCE_TEXTURE3D ? Slice : 0U)) * Sub->SlicePitch;
        if (!Ps4IsPitchAlignedForCb(Sub->RowPitch, Bpp) || Offset >= Res->TotalAllocBytes ||
            (Offset & (PS4_D3D11_SURFACE_ALIGN - 1U)) != 0)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }

        RtvOffsets[i] = (UINT)Offset;
        Rtv->Format = (View->Ps4Format != PS4_3D_FMT_UNKNOWN) ? View->Ps4Format : Res->Ps4Format;
        Rtv->Width = Sub->Width;
        Rtv->Height = Sub->Height;
        Rtv->PitchBytes = Sub->RowPitch;
        Rtv->BlendEnable = Blend->BlendEnable;
        Rtv->ColorWriteMask = Blend->ColorWriteMask;
        Rtv->Blend = Blend->Blend;
        if (Rtv->BlendEnable &&
            (Rtv->Format == PS4_3D_FMT_B8G8R8X8_UNORM || View->DxgiFormat == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB))
        {
            if (Rtv->Format == PS4_3D_FMT_B8G8R8X8_UNORM)
                Rtv->Format = PS4_3D_FMT_B8G8R8A8_UNORM;
            Rtv->Blend.SrcBlend = Ps4BlendFactorForOpaqueTarget(Rtv->Blend.SrcBlend);
            Rtv->Blend.DestBlend = Ps4BlendFactorForOpaqueTarget(Rtv->Blend.DestBlend);
        }

        TargetW = BoundRtvs ? min(TargetW, Rtv->Width) : Rtv->Width;
        TargetH = BoundRtvs ? min(TargetH, Rtv->Height) : Rtv->Height;
        BoundRtvs |= 1U << i;
    }

    Dsv = Dev->Dsv;
    HasRtv = (BoundRtvs & 1U) != 0;
    Mrt = (BoundRtvs & ~1U) != 0;
    HasDsv = (Dsv != NULL && Dsv->Resource != NULL &&
              Dsv->Resource->hAllocation != 0 &&
              Dsv->Subresource + Slice * Dsv->Resource->MipLevels < Dsv->Resource->SubresourceCount);
    if (HasDsv)
    {
        DsvSubresource = Dsv->Subresource + Slice * Dsv->Resource->MipLevels;
        DepthSamples = Dsv->Resource->MsaaSamples;
    }
    if ((Samples || DepthSamples) &&
        (BoundRtvs != 0 && HasDsv && (Samples != DepthSamples || Center != Dsv->Resource->MsaaCenter ||
          Dsv->Resource->Subresources[DsvSubresource].Width != TargetW ||
          Dsv->Resource->Subresources[DsvSubresource].Height != TargetH)))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (BoundRtvs == 0)
    {
        Samples = DepthSamples;
        Center = HasDsv && Dsv->Resource->MsaaCenter;
    }
    NoAttachments = (BoundRtvs == 0 && !HasDsv);
    TakeOcclusion = Dev->Occlusion.ActiveQueries != 0 &&
        (!NoAttachments || (Dev->HasHardwarePipelineStats && Dev->Ps && Dev->Ps->IsSupportedStage));
    /* Every record of a draw with one for each layer runs the same vertices. */
    TakePipelineStats = Dev->PipelineStats.ActiveQueries != 0 && Slice == 0U;
    if (Ps4DrawMayBeElided(NoAttachments, TakeOcclusion, TakePipelineStats,
                           Dev->Ps != NULL && Dev->Ps->DefaultVariant.UsedUavMask != 0U,
                           GsSo))
        return;
    if (GsSo || DrawAuto)
    {
        const BOOL Allowed = Dev->HasExperimentalQuerySamples;

        /* The record has one address for the samples of occlusion and of stream output. */
        const BOOL AllowOcclusion = Allowed && !(GsSo && Dev->SoStats.ActiveQueries != 0);

        /* Another way to draw can take the sample. */
        if (Dev->TrialDraw && ((TakeOcclusion && !AllowOcclusion) || (TakePipelineStats && !Allowed)))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        TakeOcclusion = TakeOcclusion && Ps4SampleQuery(&Dev->Occlusion, AllowOcclusion);
        TakePipelineStats = Ps4SampleQuery(&Dev->PipelineStats, Allowed);
    }

    DualSourceBlend = !Mrt && HasRtv && Rtvs[0].BlendEnable && Rtvs[0].ColorWriteMask != 0 &&
                      Ps4WddmUsesSrc1(&Rtvs[0].Blend);

    /* Compile/lookup shaders BEFORE reserving command space (may allocate WDDM buffers) */
    Hr = Ps4ResolveVertexStreams(Dev, &Layout, &RemappedLayout, Streams);
    if (FAILED(Hr))
    {
        Ps4SetError(Dev, Hr);
        return;
    }
    /* The records store the viewports 1..15, or the patches behind a GS and several targets, in
     * place of vertex buffers 4..31, which then go to SRV slots of the VS. */
    ViewportArray = PointGs && !GsSo &&
                    (Dev->SlicePass != 0 || (Dev->Gs->PointGsLayout.OutputFlags & PS4_GCN_GS_WRITES_VIEWPORT));
    if ((ViewportArray || (Tess && PointGs && Mrt)) &&
        ((ViewportArray && Tess && Mrt) ||
         !Ps4PackLowStreams(Dev, &Layout, &RemappedLayout, Streams,
                            Dev->HasExperimentalSrvExt ? SpilledVbs : NULL, &SpilledVbCount)))
    {
        OutputDebugStringA("ps4d3d11: no space for the vertex buffers in the P43D record\n");
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (Dev->Ps != NULL && Dev->Ps->IsSupportedStage)
    {
        PsVar = &Dev->Ps->DefaultVariant;
        if (!PsVar->Valid || PsVar->hCodeAllocation == 0)
            return;
    }
    /* With a GS the primitive ID can only come from its own output. */
    if (PsVar && !PointGs &&
        memchr(PsVar->ParamRegMap, PS4_GCN_PARAM_PRIMITIVE_ID, sizeof(PsVar->ParamRegMap)))
        VsOptions |= PS4_GCN_COMPILE_VS_PRIMITIVE_ID;
    if (Dev->Gs == NULL &&
        (Tess ? Dev->Hs->AdvancedInfo.TessOutputPrimitive == 1U :
                Ps4TranslateTopology(Dev->Topology) == PS4_3D_TOPO_POINTLIST))
        VsOptions |= PS4_GCN_COMPILE_VS_POINT_CLIP;
    if (Tess)
    {
        Hr = Ps4ResolveTessPipeline(Dev, Layout, PointGs || GsSo ? Dev->Gs : NULL, VsOptions, &TessPipeline);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        VsVar = TessPipeline.Ls;
    }
    else if (GsSo && !Dev->Gs->IsSoGeometry)
    {
        /* This variant has neither a primitive ID nor another place for its bindings. */
        Hr = (VsOptions & PS4_GCN_COMPILE_VS_PRIMITIVE_ID) != 0 ? E_NOTIMPL :
             Ps4ResolveSoVsVariant(Dev, Dev->Gs, Layout, PS4_GCN_SO_SLOTS, &VsVar);
        if (SUCCEEDED(Hr) && !Ps4VsFitsPlainSoRecord(VsVar))
            Hr = E_NOTIMPL;
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
    }
    else
        VsVar = Ps4ResolveVsVariant(Dev, Dev->Vs, Layout, VsOptions, FALSE);
    if (VsVar == NULL || VsVar->hCodeAllocation == 0)
        return;
    if (PointGs)
    {
        GsCopyVar = &Dev->Gs->GsCopyVsVariant;
        if (Dev->SlicePass != 0)
        {
            /* The primitives of the other layers go to the last viewport. */
            if ((Dev->Gs->PointGsLayout.OutputFlags & PS4_GCN_GS_WRITES_VIEWPORT) &&
                Dev->NumViewports > PS4_GCN_GS_EMPTY_VIEWPORT)
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
            GsCopyVar = Ps4GetLayerCopyVs(Dev, Dev->Gs, Slice);
            if (GsCopyVar == NULL)
                return;
        }
    }
    ExportVar = PointGs ? GsCopyVar : Tess ? TessPipeline.Ds : VsVar;

    if (DualSourceBlend && (PsVar == NULL || (PsVar->ColorOutputMask & 3U) != 3U))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    if (Mrt)
    {
        if (PsVar != NULL)
            Exports = BoundRtvs & PsVar->ColorOutputMask;
        for (i = 0; i < Dev->NumRtvs; ++i)
        {
            if ((Exports & (1U << i)) == 0)
            {
                Rtvs[i].ColorWriteMask = 0;
                continue;
            }
            IntegerExports |= (UINT64)Ps4NarrowColorExportMode(Dev->Rtvs[i]->DxgiFormat) <<
                (PS4_GCN_COMPILE_INTEGER_SHIFT + 3U * i);
            if (Rtvs[i].BlendEnable)
            {
                if (Rtvs[i].ColorWriteMask != 0 && Ps4WddmUsesSrc1(&Rtvs[i].Blend))
                {
                    Ps4SetError(Dev, E_INVALIDARG);
                    return;
                }
                if (Ps4WddmNeedsPackedBlendExport(Rtvs[i].Format))
                    Fp16 |= 1U << i;
            }
        }
        if (PsVar != NULL)
        {
            UINT64 Options = IntegerExports | PS4_GCN_COMPILE_MRT |
                             (Exports << PS4_GCN_COMPILE_MRT_SHIFT) | Fp16;
            Hr = Ps4ResolvePsVariant(Dev, Options, NULL, &PsVar);
            if (FAILED(Hr))
            {
                Ps4SetError(Dev, Hr);
                return;
            }
        }
    }
    else if (HasRtv && Ps4NarrowColorExportMode(Dev->Rtvs[0]->DxgiFormat) != 0)
    {
        if (DualSourceBlend)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (PsVar != NULL && (PsVar->ColorOutputMask & 1U))
        {
            IntegerExports = (UINT64)Ps4NarrowColorExportMode(Dev->Rtvs[0]->DxgiFormat) <<
                             PS4_GCN_COMPILE_INTEGER_SHIFT;
            Hr = Ps4ResolvePsVariant(Dev, IntegerExports | PS4_GCN_COMPILE_MRT0_ONLY, NULL, &PsVar);
            if (FAILED(Hr))
            {
                Ps4SetError(Dev, Hr);
                return;
            }
        }
        else
        {
            Rtvs[0].ColorWriteMask = 0;
        }
    }
    else if (PsVar != NULL)
    {
        BOOL Packed = Rtvs[0].BlendEnable && Ps4WddmNeedsPackedBlendExport(Rtvs[0].Format) &&
                      (PsVar->ColorOutputMask & 1U) != 0;
        UINT Options = 0;

        if (DualSourceBlend)
        {
            PsVar = Packed ? &Dev->Ps->PackedDualSourceVariant : &Dev->Ps->DualSourceVariant;
            if (Packed)
                Options = PS4_GCN_COMPILE_FP16_MRT0 | PS4_GCN_COMPILE_FP16_MRT1;
        }
        else if (Packed)
        {
            PsVar = &Dev->Ps->PackedMrt0Variant;
            Options = PS4_GCN_COMPILE_FP16_MRT0 | PS4_GCN_COMPILE_MRT0_ONLY;
        }

        if (!PsVar->Valid)
        {
            HRESULT Hr = Ps4CompileShaderVariant(Dev, Dev->Ps, NULL, 0, 0, Options, FALSE, NULL, PsVar);
            if (FAILED(Hr))
            {
                Ps4SetError(Dev, Hr);
                return;
            }
        }
    }

    if (Samples && PsVar && Dev->HasExperimentalMsaaPerSample)
    {
        UINT64 Options = PsVar->CompileOptions |
            (Samples == 4U ? PS4_GCN_COMPILE_PS_MSAA4 : PS4_GCN_COMPILE_PS_MSAA8);
        if (Center)
            Options |= PS4_GCN_COMPILE_PS_MSAA_CENTER;
        Hr = Ps4ResolvePsVariant(Dev, Options, NULL, &PsVar);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        if (PsVar->ExportsSampleMask && !Dev->HasExperimentalMsaaCoverage)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
    }
    PsUavMask = PsVar ? PsVar->UsedUavMask : 0U;

    Ds = Dev->DepthStencilState ? Dev->DepthStencilState : &Dev->DefaultDepthStencilState;
    Rs = Dev->RasterizerState ? Dev->RasterizerState : &Dev->DefaultRasterizerState;
    Topology = Ps4TranslateTopology(Dev->Topology);
    if (!Topology)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    RasterTopology = Topology;
    if (Tess)
    {
        RasterTopology = Ps4TessTopology(Dev->Hs);
        Hr = Ps4EnsureTessRing(Dev);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
    }
    if (PointGs &&
        (!Ps4WddmGeometryGsTopologyValid(
             Dev->Gs->PointGsLayout.InputVertices, RasterTopology) ||
         SeparateSrvs || !Dev->Gs->DefaultVariant.Valid || !Dev->Gs->GsCopyVsVariant.Valid))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (PointGs && !NoAttachments && Dev->SlicePass == 0 &&
        (Dev->Gs->PointGsLayout.OutputFlags & PS4_GCN_GS_WRITES_LAYER))
    {
        /* D3D11 requires equal array sizes; never address past the smallest view. */
        Layers = PS4_3D_MAX_LAYERS;
        for (i = 0; i < Dev->NumRtvs; ++i)
        {
            const PS4_D3D11_RTV *View = Dev->Rtvs[i];

            if (BoundRtvs & (1U << i))
                Layers = min(Layers, Ps4ViewLayers(View->Resource,
                                                   &View->Resource->Subresources[View->Subresource],
                                                   View->FirstArraySlice, View->ArraySize,
                                                   View->WSize, FALSE));
        }
        if (HasDsv)
            Layers = min(Layers, Ps4ViewLayers(Dsv->Resource,
                                               &Dsv->Resource->Subresources[Dsv->Subresource],
                                               Dsv->FirstArraySlice, Dsv->ArraySize, 1U, TRUE));
        /* 0 also covers MSAA arrays and depth arrays with stencil, which Ps4SlicePasses splits. */
        if (Layers == 0U)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        /* The target height is also the distance between the layers. */
        for (i = 0; Layers > 1U && i < Dev->NumRtvs; ++i)
        {
            if (BoundRtvs & (1U << i))
                Rtvs[i].Height = Ps4LayerRows(Dev->Rtvs[i]->Resource,
                                              &Dev->Rtvs[i]->Resource->Subresources[Dev->Rtvs[i]->Subresource]);
        }
    }
    if (GsSo && (Mrt || !PsVar || SeparateSrvs || Samples || DepthSamples ||
                 (PointGs && Dev->Gs->PointGsLayout.OutputFlags != 0U) ||
                 (Tess && !PointGs && (ExportVar->VsDistanceMasks != 0U ||
                                       ExportVar->ParamCount > PS4_3D_MAX_INTERP_PARAMS))))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    PrivateVsSrvs = SpilledVbCount != 0 || Ps4UsesExtSrvSlots(VsVar->SrvSlots);
    if (PsVar != NULL && !PrivateVsSrvs)
    {
        BOOL Conflict = FALSE;

        for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        {
            UINT VsSlot = VsVar->SrvSlots[i];
            UINT PsSlot = PsVar->SrvSlots[i];

            if (VsSlot != PS4_GCN_UNUSED_BINDING && PsSlot != PS4_GCN_UNUSED_BINDING &&
                !Ps4SameDrawSrv(Dev->VsSrvs[VsSlot], Dev->PsSrvs[PsSlot]))
                Conflict = TRUE;
        }
        if (Conflict)
        {
            UINT64 Options = VsVar->CompileOptions;
            /* An LS has no variant with moved bindings, and an ES has no table of its own. */
            if (Tess || !Ps4BuildVsBindingMap(Dev, VsVar, PsVar, &Options, &SeparateSrvs) ||
                (PointGs && SeparateSrvs))
            {
                OutputDebugStringA("ps4d3d11: VS/PS bindings overflow the shared P43D table\n");
                PrivateVsSrvs = TRUE;
            }
            else if (SeparateSrvs &&
                (!HasRtv || Mrt || HasDsv || Samples || DepthSamples || TakeOcclusion || TakePipelineStats ||
                 Dev->PredicationQuery || Indexed || IsIndirect || DualSourceBlend ||
                 Rtvs[0].Format != PS4_3D_FMT_R8G8B8A8_UNORM || !(Dev->SampleMask & 1U) ||
                 PsVar->ForceEarlyDepthStencil || IntegerExports || PS4_3D_TOPO_IS_ADJACENCY(Topology) ||
                 Rs->DepthBias || Rs->SlopeScaledDepthBias != 0.0f ||
                 VsVar->ParamCount > PS4_3D_MAX_INTERP_PARAMS || PsVar->ParamCount > PS4_3D_MAX_INTERP_PARAMS ||
                 (Options & PS4_GCN_COMPILE_VS_PRIMITIVE_ID) || VsVar->VsDistanceMasks ||
                 VsVar->UsesVolumeMipLoads || PsVar->UsesVolumeMipLoads ||
                 Ps4UsesExtSrvSlots(PsVar->SrvSlots)))
            {
                OutputDebugStringA("ps4d3d11: draw outside the private P43D v7 SRV subset\n");
                PrivateVsSrvs = TRUE;
            }
            else if (SeparateSrvs &&
                     (!Ps4PrepareSeparateDrawSrvs(Dev, VsVar, Dev->VsSrvs, SplitVs) ||
                      !Ps4PrepareSeparateDrawSrvs(Dev, PsVar, Dev->PsSrvs, SplitPs)))
            {
                OutputDebugStringA("ps4d3d11: SRV outside the private P43D v7 texture subset\n");
                PrivateVsSrvs = TRUE;
            }
            else
            {
                VsVar = Ps4ResolveVsVariant(Dev, Dev->Vs, Layout, Options, SeparateSrvs);
                if (VsVar == NULL || VsVar->hCodeAllocation == 0)
                    return;
                if (!PointGs)
                    ExportVar = VsVar;
            }
            if (PrivateVsSrvs)
                SeparateSrvs = FALSE;
        }
    }
    if (PrivateVsSrvs && !Dev->HasExperimentalSrvExt)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    /* Records with a GS, stream output or samples and private VS tables have no space for the
     * mips of volumes. The mip chain of the texture unit does without. */
    if (VsVar->UsesVolumeMipLoads && !Tess && !(GsSo && !PointGs) &&
        (PointGs || Samples || PrivateVsSrvs) && Ps4VolumesHaveNativeMips(VsVar, Dev->VsSrvs))
    {
        VsVar = Ps4ResolveVsVariant(Dev, Dev->Vs, Layout,
                                    VsVar->CompileOptions | PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS, FALSE);
        if (VsVar == NULL || VsVar->hCodeAllocation == 0)
            return;
        if (!PointGs)
            ExportVar = VsVar;
    }
    if (PsVar != NULL && PsVar->UsesVolumeMipLoads && (PointGs || GsSo || Samples) &&
        Ps4VolumesHaveNativeMips(PsVar, Dev->PsSrvs))
    {
        Hr = Ps4ResolvePsVariant(Dev, PsVar->CompileOptions | PS4_GCN_COMPILE_NATIVE_VOLUME_MIPS, NULL, &PsVar);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
    }

    if (PsVar != NULL)
    {
        Hr = Ps4LinkCachedInterpolators(Dev, ExportVar, &PsVar, PsInputControls, &PsInputCount);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        if (SeparateSrvs && PsInputCount > PS4_3D_MAX_INTERP_PARAMS)
        {
            OutputDebugStringA("ps4d3d11: linked PS exceeds the private P43D v7 interpolator limit\n");
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
    }

    UsesVolumeMipLoads = VsVar->UsesVolumeMipLoads || (PsVar != NULL && PsVar->UsesVolumeMipLoads);
    UsesVolumeMipLoads |= Tess && Ps4TessUsesVolumeMips(&TessPipeline);
    if ((PointGs || GsSo) && UsesVolumeMipLoads)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (GsSo && SeparateSrvs)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    Ps4DumpDraw(Dev, VsVar, PsVar, SeparateSrvs);
    if (Samples && UsesVolumeMipLoads)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    Predicate = Ps4GetDrawPredicate(Dev);
    if (PsUavMask)
    {
        if (!Dev->HasExperimentalPsUavs)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        ZeroMemory(PsUavBindings, sizeof(PsUavBindings));
        PsCounterCount = Ps4SlotRange(PsVar->UsedUavCounterMask, &FirstPsUav);
        PsUavCount = Ps4SlotRange(PsUavMask, &FirstPsUav);
        for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
        {
            if ((PsUavMask & (1U << i)) == 0U)
                continue;
            if (Dev->PsUavs[i] == NULL && PsVar->PsUavs[i].Dim != PS4_GCN_UAV_BUFFER)
                PsUavBindings[i].Flags = PS4_3D_PS_UAV_NULL_IMAGE;
            if (Dev->PsUavs[i] != NULL &&
                !Ps4FillPsUavBinding(Dev->PsUavs[i], &PsVar->PsUavs[i], &PsUavBindings[i], &PsUavOffsets[i]))
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
        }
    }
    if (GsSo)
    {
        Hr = Ps4PrepareSoTargets(Dev, Dev->Gs, SoSlots, &ActiveSoTargets);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        for (i = 0; i < PS4_3D_MAX_WDDM_VBS; ++i)
            for (UINT j = 0; j < PS4_GCN_SO_SLOTS; ++j)
                if ((SoSlots & (1U << j)) &&
                    Streams[i].Resource == Dev->SoTargets[j])
                {
                    Ps4SetError(Dev, E_INVALIDARG);
                    return;
                }
    }
    if (Tess)
        TessTables = Ps4TessTables(&TessPipeline);
    if (GsDescriptors && !Tess &&
        (SeparateSrvs ||
         !Ps4PlanGsBindings(Dev, &Dev->Gs->DefaultVariant, VsVar, PsVar, PrivateVsSrvs,
                            &MappedBindings[0])))
    {
        OutputDebugStringA("ps4d3d11: GS bindings do not fit the P43D record\n");
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if ((TessTables != 0 || (Tess && GsDescriptors)) &&
        (!Ps4PlanTessBindings(Dev, TessPipeline.Hs, TessPipeline.Ds,
                              GsDescriptors ? &Dev->Gs->DefaultVariant : NULL,
                              VsVar, PsVar, PrivateVsSrvs, MappedBindings) ||
         (GsSo && (!Ps4GsSrvsFitSoRecord(Dev, &MappedBindings[0]) ||
                   !Ps4GsSrvsFitSoRecord(Dev, &MappedBindings[1])))))
    {
        OutputDebugStringA("ps4d3d11: HS, DS and GS bindings do not fit the P43D record\n");
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (GsDescriptors && GsSo && !Ps4GsSrvsFitSoRecord(Dev, GsBindings))
    {
        OutputDebugStringA("ps4d3d11: GS views do not fit the P43D stream-output record\n");
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (PrivateVsSrvs)
    {
        ExtSrvs[0].Stage = PS4_3D_EXT_STAGE_VS;
        ExtSrvs[0].BaseSlots = (1U << PS4_3D_SRV_BASE_SLOTS) - 1U;
        ExtSrvs[0].Slots = VsVar->SrvSlots;
        ExtSrvs[0].Views = Dev->VsSrvs;
        ExtSrvs[0].VolumeMips = VsVar->UsesVolumeMipLoads;
        ExtSrvs[0].Vbs = SpilledVbs;
        ExtSrvs[0].VbCount = SpilledVbCount;
    }
    if (PsVar != NULL && Ps4UsesExtSrvSlots(PsVar->SrvSlots))
    {
        ExtSrvs[1].Stage = PS4_3D_EXT_STAGE_PS;
        ExtSrvs[1].Slots = PsVar->SrvSlots;
        ExtSrvs[1].Views = Dev->PsSrvs;
    }
    if (GsDescriptors)
    {
        ExtSrvs[2].Stage = PS4_3D_EXT_STAGE_GS;
        ExtSrvs[2].BaseSlots = GsBindings->ExtBaseSlots;
        ExtSrvs[2].Slots = Dev->Gs->DefaultVariant.SrvSlots;
        ExtSrvs[2].Views = Dev->GsSrvs;
    }
    if (TessTables)
    {
        ExtSrvs[3].Stage = PS4_3D_EXT_STAGE_HS;
        ExtSrvs[3].BaseSlots = MappedBindings[0].ExtBaseSlots;
        ExtSrvs[3].Slots = TessPipeline.Hs->SrvSlots;
        ExtSrvs[3].Views = Dev->HsSrvs;
        ExtSrvs[3].VolumeMips = TessPipeline.Hs->UsesVolumeMipLoads;
        ExtSrvs[4].Stage = PS4_3D_EXT_STAGE_DS;
        ExtSrvs[4].BaseSlots = MappedBindings[1].ExtBaseSlots;
        ExtSrvs[4].Slots = TessPipeline.Ds->SrvSlots;
        ExtSrvs[4].Views = Dev->DsSrvs;
        ExtSrvs[4].VolumeMips = TessPipeline.Ds->UsesVolumeMipLoads;
    }
    /* Ps4WddmValidExtLayout lists the record layouts that take an extension. */
    if (!Ps4MeasureExtSrvs(ExtSrvs, ARRAYSIZE(ExtSrvs), &ExtBytes, &ExtBindings) ||
        (ExtBytes != 0 &&
         (!Dev->HasExperimentalSrvExt || GsSo || DrawAuto || SeparateSrvs)))
    {
        OutputDebugStringA("ps4d3d11: draw outside the P43D SRV extension\n");
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (PointGs)
    {
        Hr = Ps4EnsurePointGsRing(Dev, &Dev->Gs->PointGsLayout, &PointGsRingBytes);
        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
    }
    TakeSoStats = GsSo && Dev->SoStats.ActiveQueries != 0;
    QueryPatch = TakeOcclusion + TakePipelineStats + TakeSoStats + (Predicate != NULL);
    /* The vertex count comes from slot 0, which must not have been folded. */
    if (DrawAuto && (Streams[0].Resource != Dev->DrawAutoSource ||
                     Streams[0].Offset != Dev->VertexOffsets[0] ||
                     Streams[0].Stride != Dev->VertexStrides[0] ||
                     PointGs || GsSo || Mrt || SeparateSrvs ||
                     UsesVolumeMipLoads || Indexed || IsIndirect))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    ScratchBytes = Ps4ScratchWaveBytes(Ps4ScratchWaveBytes(0U, VsVar), PsVar);
    if (Tess)
        ScratchBytes = Ps4ScratchWaveBytes(Ps4ScratchWaveBytes(ScratchBytes, TessPipeline.Hs), TessPipeline.Ds);
    if (PointGs || (GsSo && Dev->Gs->IsSoGeometry))
        ScratchBytes = Ps4ScratchWaveBytes(ScratchBytes, &Dev->Gs->DefaultVariant);
    Hr = Ps4EnsureScratchRing(Dev, ScratchBytes);
    if (FAILED(Hr))
    {
        Ps4SetError(Dev, Hr);
        return;
    }
    /* VS, PS, DSV, index, indirect; then the VB, CB, SRV and RTV arrays. */
    MaxDrawBindings = 5U + PS4_3D_MAX_WDDM_VBS + PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS +
                      PS4_3D_MAX_PS_SRVS + Dev->NumRtvs +
                      (SeparateSrvs ? PS4_3D_MAX_VS_SRVS : 0U) +
                      PsUavCount + PsCounterCount + (PointGs ? 3U : 0U) + (Tess ? 3U : 0U) +
                      (GsSo ? ActiveSoTargets * 2U : 0U) + (DrawAuto ? 1U : 0U) + ExtBindings +
                      (ScratchBytes != 0U ? 1U : 0U);
    ExtBytes += Ps4ExtSectionBytes(ScratchBytes != 0U, ExtBytes);
    ExtBytes += Ps4ExtSectionBytes(PsUavCount, ExtBytes);
    ExtBytes += Ps4ExtSectionBytes(PsCounterCount, ExtBytes);
    if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD) + ExtBytes,
                               MaxDrawBindings + QueryPatch, MaxDrawBindings + QueryPatch))
    {
        return;
    }

    CmdOff = Dev->CommandOffset;
    Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
    Ps4InitCmdHeader(Cmd, PS4_3D_OP_DRAW);
    if (DrawAuto)
        Cmd->Version = (Tess ? PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO : PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO) |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    else if (Tess)
        Cmd->Version = (GsSo ? PS4_WDDM_3D_CMD_VERSION_TESS_SO :
                        PointGs ? (Mrt ? PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT : PS4_WDDM_3D_CMD_VERSION_TESS_GS) :
                        Mrt ? PS4_WDDM_3D_CMD_VERSION_TESS_MRT : PS4_WDDM_3D_CMD_VERSION_TESS) |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    else if (GsSo)
    {
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_GS_SO |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    }
    else if (PointGs)
    {
        Cmd->Version = (Mrt ? PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT :
                        (Dev->Gs->PointGsLayout.Instances > 1U || GsDescriptors)
                            ? PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS
                            : Ps4WddmGeometryGsVersion(
                                  Dev->Gs->PointGsLayout.InputVertices)) |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    }
    else if (Mrt)
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_MRT |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    else if (SeparateSrvs)
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    else if (UsesVolumeMipLoads)
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS |
                       PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    if (Mrt)
    {
        PS4_3D_MRT_DRAW *Targets = Ps4WddmMrtMutable(Cmd);

        Targets->ExportMask = Exports;
        Targets->Fp16Mask = Fp16;
        if (UsesVolumeMipLoads && !Tess)
            Targets->Flags = PS4_3D_MRT_VOLUME_MIPS;
    }
    if (Samples)
    {
        if (BoundRtvs != 0)
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
        if (HasDsv)
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
        if (Center)
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER;
        if (PsVar && PsVar->IteratesSamples)
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_PER_SAMPLE;
        if (PsVar && PsVar->ExportsSampleMask)
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_MASK_EXPORT;
        else if (PsVar && HasRtv && BlendState->AlphaToCoverage && (!Mrt || (Exports & 1U)))
            Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_ALPHA_COVERAGE;
        Cmd->RtvSampleCount = Samples;
        Cmd->RtvSampleMask = Dev->SampleMask;
    }
    else if ((Dev->SampleMask & 1U) == 0)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES;
    if (PsVar != NULL && PsVar->ForceEarlyDepthStencil)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL;
    if (IntegerExports)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER;
    if (PS4_3D_TOPO_IS_ADJACENCY(Topology))
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_ADJACENCY;
    if ((HasDsv || Rs->DepthBias == 0) && PS4_3D_TOPO_IS_TRIANGLE(RasterTopology) &&
        (Rs->DepthBias != 0 || Rs->SlopeScaledDepthBias != 0.0f))
    {
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS;
        Cmd->DepthBias.Constant = Rs->DepthBias;
        Cmd->DepthBias.Slope = Rs->SlopeScaledDepthBias;
        Cmd->DepthBias.Clamp = Rs->DepthBiasClamp;
    }

    /* Draw Flags (computed before patching DsvAddress so WriteOperation matches KMD validation) */
    if (Indexed)
    {
        DrawFlags |= PS4_3D_DRAW_INDEXED;
        if (Dev->IndexFormat == DXGI_FORMAT_R32_UINT)
            DrawFlags |= PS4_3D_DRAW_INDEX_32BIT;
    }
    if (Rs->ScissorEnable)
        DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
    if (Rs->FrontCounterClockwise)
        DrawFlags |= PS4_3D_DRAW_FRONT_CCW;
    if (Rs->Wireframe)
        DrawFlags |= PS4_3D_DRAW_WIREFRAME;
    if (!Rs->DepthClipEnable)
        DrawFlags |= PS4_3D_DRAW_DEPTH_CLIP_DISABLE;
    if (Rtvs[0].BlendEnable)
        DrawFlags |= PS4_3D_DRAW_BLEND_ENABLE;
    if (DualSourceBlend)
        DrawFlags |= PS4_3D_DRAW_DUAL_SOURCE_BLEND;
    if (Ds->DepthEnable && HasDsv)
    {
        DrawFlags |= PS4_3D_DRAW_DEPTH_ENABLE;
        if (Ds->DepthWrite && (Dsv->Flags & PS4_D3D11_DSV_READ_ONLY_DEPTH) == 0)
            DrawFlags |= PS4_3D_DRAW_DEPTH_WRITE;
    }
    if (Ds->StencilEnable && HasDsv)
        DrawFlags |= PS4_3D_DRAW_STENCIL_ENABLE;
    if (PsVar != NULL && PsVar->UsesKill)
        DrawFlags |= PS4_3D_DRAW_PS_KILL_ENABLE;
    if (PsVar != NULL && PsVar->UsesDepthOut)
        DrawFlags |= PS4_3D_DRAW_PS_DEPTH_EXPORT;
    if (VsVar->UsesInstanceId || InstanceCount > 1U || StartInstanceLocation != 0U || IsIndirect)
        DrawFlags |= PS4_3D_DRAW_VS_INSTANCED;
    if (IsIndirect)
        DrawFlags |= PS4_3D_DRAW_INDIRECT;

    Cmd->DrawFlags = DrawFlags;

    for (i = 0; i < Dev->NumRtvs; ++i)
    {
        PS4_D3D11_RESOURCE *Res;
        UINT PatchOff;

        if ((BoundRtvs & (1U << i)) == 0)
            continue;
        Res = Dev->Rtvs[i]->Resource;
        if (i == 0)
        {
            Cmd->RtvFormat = Rtvs[0].Format;
            Cmd->RtvWidth = Rtvs[0].Width;
            Cmd->RtvHeight = Rtvs[0].Height;
            Cmd->RtvPitchBytes = Rtvs[0].PitchBytes;
            PatchOff = FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress);
        }
        else
        {
            Ps4WddmMrtMutable(Cmd)->Rtvs[i - 1] = Rtvs[i];
            PatchOff = Ps4WddmMrtPatchOffset(Cmd, i - 1);
        }
        Ps4AddPatchAddr(Dev, CmdOff, PatchOff, Res->hAllocation, RtvOffsets[i], TRUE);
        Ps4MarkResourceQueued(Dev, Res);
    }

    /* Depth/Stencil Target */
    if (HasDsv)
    {
        PS4_D3D11_RESOURCE *Res = Dsv->Resource;
        const PS4_D3D11_SUBRESOURCE *Sub = &Res->Subresources[DsvSubresource];
        BOOL DsvWrite = ((Cmd->DrawFlags & (PS4_3D_DRAW_DEPTH_WRITE | PS4_3D_DRAW_STENCIL_ENABLE)) != 0);

        Cmd->DsvFormat = (ULONG)((Dsv->Ps4Format != PS4_3D_FMT_UNKNOWN) ? Dsv->Ps4Format : Res->Ps4Format);
        Cmd->DsvWidth = Sub->Width;
        Cmd->DsvHeight = Layers > 1U ? Ps4LayerRows(Res, Sub) : Sub->Height;
        Cmd->DsvPitchBytes = Sub->RowPitch;
        Cmd->DsvStencilOffset = Ps4DsvStencilOffset(Sub);
        if ((Cmd->DrawFlags & (PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_STENCIL_ENABLE)) != 0)
            Ps4UseHtile(Dev, Res, Cmd, FALSE);
        DsvWrite |= (Cmd->DrawFlags & PS4_3D_DRAW_HTILE) != 0;
        if (TargetW == 0)
        {
            TargetW = Sub->Width;
            TargetH = Sub->Height;
        }

        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
                        Res->hAllocation, Sub->Offset, DsvWrite);
        Ps4MarkResourceQueued(Dev, Res);
    }

    Cmd->Topology = Topology;
    Cmd->VertexOrIndexCount = DrawAuto ? 0U : VertexOrIndexCount;
    Cmd->InstanceCount = InstanceCount;
    Cmd->StartVertexOrIndex = StartVertexOrIndex;
    Cmd->BaseVertexLocation = BaseVertexLocation;
    Cmd->StartInstanceLocation = StartInstanceLocation;
    if (DrawAuto)
    {
        Cmd->DrawAuto.CursorAddress = 0ULL;
        Cmd->DrawAuto.OffsetBytes = Streams[0].Offset;
        Cmd->DrawAuto.StrideBytes = Streams[0].Stride;
        Cmd->DrawAuto.BufferBytes = Dev->DrawAutoSource->ByteSize;
        Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET,
                        Dev->DrawAutoSource->hSoCursor, 0, FALSE);
    }

    /* Index Buffer */
    if (Indexed && Dev->IndexBuffer != NULL)
    {
        PS4_D3D11_RESOURCE *Ib = Dev->IndexBuffer;
        UINT IbOff = Dev->IndexOffset;
        if (IbOff < Ib->TotalAllocBytes)
        {
            Cmd->IndexBufferByteSize = (Ib->ByteSize > IbOff) ? (Ib->ByteSize - IbOff) : 0;
            Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress),
                            Ib->hAllocation, IbOff, FALSE);
            Ps4MarkResourceQueued(Dev, Ib);
        }
    }

    /* GPU Indirect Draw Arguments Buffer */
    if (IsIndirect)
    {
        Cmd->IndirectBufferByteSize = Indexed ? 20UL : 16UL;
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress),
                        IndirectBuf->hAllocation, IndirectOffset, FALSE);
        Ps4MarkResourceQueued(Dev, IndirectBuf);
    }

    /* Viewport */
    if (Dev->NumViewports > 0)
    {
        Cmd->ViewportX = Dev->Viewports[0].TopLeftX;
        Cmd->ViewportY = Dev->Viewports[0].TopLeftY;
        Cmd->ViewportWidth = Dev->Viewports[0].Width;
        Cmd->ViewportHeight = Dev->Viewports[0].Height;
        Cmd->ViewportMinDepth = Dev->Viewports[0].MinDepth;
        Cmd->ViewportMaxDepth = Dev->Viewports[0].MaxDepth;
    }
    else
    {
        Cmd->ViewportX = 0.0f;
        Cmd->ViewportY = 0.0f;
        Cmd->ViewportWidth = (FLOAT)TargetW;
        Cmd->ViewportHeight = (FLOAT)TargetH;
        Cmd->ViewportMinDepth = 0.0f;
        Cmd->ViewportMaxDepth = 1.0f;
    }

    Ps4ViewportScissor(Dev, Rs->ScissorEnable, 0,
                       NoAttachments ? INT_MAX : (LONG)TargetW,
                       NoAttachments ? INT_MAX : (LONG)TargetH, &Scissor);
    Cmd->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd->ScissorLeft = Scissor.left;
    Cmd->ScissorTop = Scissor.top;
    Cmd->ScissorRight = Scissor.right;
    Cmd->ScissorBottom = Scissor.bottom;

    /* Rasterizer / Blend / Depth-Stencil State */
    Cmd->CullMode = Rs->CullMode;
    Cmd->ColorWriteMask = (PsVar != NULL && (PsVar->ColorOutputMask & 1U) == 0) ? 0 : Rtvs[0].ColorWriteMask;
    Cmd->Blend = Rtvs[0].Blend;
    memcpy(Cmd->BlendFactor, Dev->BlendFactor, sizeof(Cmd->BlendFactor));
    Cmd->DepthFunc = Ds->DepthFunc;
    Cmd->StencilRef = Dev->StencilRef;
    Cmd->StencilReadMask = Ds->StencilReadMask;
    Cmd->StencilWriteMask = (HasDsv && (Dsv->Flags & PS4_D3D11_DSV_READ_ONLY_STENCIL) != 0)
        ? 0UL : Ds->StencilWriteMask;
    Cmd->FrontStencil = Ds->FrontStencil;
    if ((Cmd->DrawFlags & PS4_3D_DRAW_STENCIL_ENABLE) != 0 &&
        Ps4WddmDsvHasStencil(Cmd->DsvFormat) &&
        memcmp(&Ds->FrontStencil, &Ds->BackStencil, sizeof(Ds->FrontStencil)) != 0)
    {
        Cmd->BackStencil = Ds->BackStencil;
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL;
    }

    /* Vertex Shader */
    Cmd->Vs.CodeSizeBytes = VsVar->CodeSizeBytes;
    Cmd->Vs.PgmRsrc1 = VsVar->PgmRsrc1;
    Cmd->Vs.PgmRsrc2 = VsVar->PgmRsrc2;
    Cmd->Vs.ParamCount = ExportVar->ParamCount;
    if (Cmd->Vs.ParamCount > PS4_3D_MAX_INTERP_PARAMS ||
        PsInputCount > PS4_3D_MAX_INTERP_PARAMS)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP;
    if (VsVar->CompileOptions & PS4_GCN_COMPILE_VS_PRIMITIVE_ID)
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID;
    if (ExportVar->VsDistanceMasks)
    {
        Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES;
        Cmd->Vs.VsDistanceMasks = ExportVar->VsDistanceMasks;
    }
    Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress),
                    VsVar->hCodeAllocation, 0, FALSE);
    VsVar->LastQueuedBatch = Dev->CurrentBatch;
    if (Tess)
    {
        Ps4EmitTessStages(Dev, Cmd, CmdOff, &TessPipeline);
        if (UsesVolumeMipLoads)
            Ps4WddmTessMutable(Cmd)->Flags |= PS4_3D_TESS_VOLUME_MIPS;
    }

    if (PointGs && !GsSo)
    {
        PS4_D3D11_SHADER_VARIANT *GsVar = &Dev->Gs->DefaultVariant;
        PS4_D3D11_SHADER_VARIANT *CopyVar = GsCopyVar;
        Cmd->PointGs.Gs.CodeSizeBytes = GsVar->CodeSizeBytes;
        Cmd->PointGs.Gs.PgmRsrc1 = GsVar->PgmRsrc1;
        Cmd->PointGs.Gs.PgmRsrc2 = GsVar->PgmRsrc2;
        Cmd->PointGs.GsCopyVs.CodeSizeBytes = CopyVar->CodeSizeBytes;
        Cmd->PointGs.GsCopyVs.PgmRsrc1 = CopyVar->PgmRsrc1;
        Cmd->PointGs.GsCopyVs.PgmRsrc2 = CopyVar->PgmRsrc2;
        Cmd->PointGs.RingBytes = PointGsRingBytes;
        Cmd->PointGs.EsItemDwords = Dev->Gs->PointGsLayout.EsItemDwords;
        Cmd->PointGs.GsVertexDwords = Dev->Gs->PointGsLayout.GsVertexDwords;
        Cmd->PointGs.MaxVertices = Dev->Gs->PointGsLayout.MaxVertices;
        Cmd->PointGs.OutputPrimitive = Dev->Gs->PointGsLayout.OutputPrimitive;
        Cmd->PointGs.InputVertices = Dev->Gs->PointGsLayout.InputVertices;
        Cmd->PointGs.Instances = Dev->Gs->PointGsLayout.Instances;
        if (Dev->SlicePass == 0 && (Dev->Gs->PointGsLayout.OutputFlags & PS4_GCN_GS_WRITES_LAYER))
            Cmd->PointGs.OutputFlags |= PS4_3D_GS_WRITES_LAYER;
        Cmd->PointGs.Layers = Layers;
        if (ViewportArray)
        {
            Cmd->PointGs.OutputFlags |= PS4_3D_GS_WRITES_VIEWPORT;
            for (i = 1; i < min(Dev->NumViewports, Dev->SlicePass != 0 ? PS4_GCN_GS_EMPTY_VIEWPORT :
                                                                         PS4_3D_MAX_VIEWPORTS); ++i)
            {
                const D3D10_DDI_VIEWPORT *Vp = &Dev->Viewports[i];
                PS4_3D_VIEWPORT *Out = &Cmd->ExtraViewports[i - 1];

                Out->X = Vp->TopLeftX;
                Out->Y = Vp->TopLeftY;
                Out->Width = Vp->Width;
                Out->Height = Vp->Height;
                Out->MinDepth = Vp->MinDepth;
                Out->MaxDepth = Vp->MaxDepth;
                Ps4ViewportScissor(Dev, Rs->ScissorEnable, i,
                                   NoAttachments ? MAXSHORT : (LONG)TargetW,
                                   NoAttachments ? MAXSHORT : (LONG)TargetH, &Scissor);
                /* Slots left at zero cover no pixels. */
                if (Scissor.left >= 0 && Scissor.top >= 0 &&
                    Scissor.left < Scissor.right && Scissor.top < Scissor.bottom &&
                    Scissor.left <= MAXSHORT && Scissor.top <= MAXSHORT)
                    Ps4WddmSetGsScissor(Cmd, i, Scissor.left, Scissor.top,
                                        min(Scissor.right, MAXSHORT), min(Scissor.bottom, MAXSHORT));
            }
        }
        Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_POINT_GS_CODE_PATCH_OFFSET,
                        GsVar->hCodeAllocation, 0, FALSE);
        Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET,
                        CopyVar->hCodeAllocation, 0, FALSE);
        Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_POINT_GS_RING_PATCH_OFFSET,
                        Dev->hPointGsRing, 0, TRUE);
        GsVar->LastQueuedBatch = Dev->CurrentBatch;
        CopyVar->LastQueuedBatch = Dev->CurrentBatch;
        Dev->PointGsRingBatch = Dev->CurrentBatch;
    }
    if (GsSo)
    {
        PS4_D3D11_SHADER *So = Dev->Gs;
        Cmd->GsSo.RasterizedStream = So->SoRasterizedStream;
        Cmd->GsSo.GeometryPresent = So->IsSoGeometry ? 1UL : 0UL;
        for (i = 0; i < PS4_GCN_SO_SLOTS; ++i)
        {
            PS4_D3D11_RESOURCE *Target = Dev->SoTargets[i];
            PS4_3D_SO_TARGET *Record = &Cmd->GsSo.Targets[i];
            if (!(SoSlots & (1U << i)))
                continue;
            Record->BufferBytes = Target->ByteSize;
            Record->StrideBytes = So->SoStrideBytes[i];
            Record->OffsetBytes = Dev->SoOffsetBytes[i];
            Record->Enabled = 1UL;
            Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i),
                            Target->hAllocation, 0, TRUE);
            Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i),
                            Target->hSoCursor, 0, TRUE);
            Ps4MarkResourceQueued(Dev, Target);
            for (UINT e = 0; e < So->SoEntryCount; ++e)
                if (So->SoEntries[e].OutputSlot == i)
                    Cmd->GsSo.Streams[i] = So->SoEntries[e].Stream;
            Target->SoStrideBytes = So->SoStrideBytes[i];
            Dev->SoOffsetBytes[i] = UINT_MAX;
        }
        if (So->IsSoGeometry)
        {
            PS4_D3D11_SHADER_VARIANT *GsVar = &So->DefaultVariant;
            PS4_D3D11_SHADER_VARIANT *CopyVar = &So->GsCopyVsVariant;
            Cmd->GsSo.Geometry.Gs.CodeSizeBytes = GsVar->CodeSizeBytes;
            Cmd->GsSo.Geometry.Gs.PgmRsrc1 = GsVar->PgmRsrc1;
            Cmd->GsSo.Geometry.Gs.PgmRsrc2 = GsVar->PgmRsrc2;
            Cmd->GsSo.Geometry.GsCopyVs.CodeSizeBytes = CopyVar->CodeSizeBytes;
            Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc1 = CopyVar->PgmRsrc1;
            Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc2 = CopyVar->PgmRsrc2;
            Cmd->GsSo.Geometry.RingBytes = PointGsRingBytes;
            Cmd->GsSo.Geometry.EsItemDwords = So->PointGsLayout.EsItemDwords;
            Cmd->GsSo.Geometry.GsVertexDwords = So->PointGsLayout.GsVertexDwords;
            Cmd->GsSo.Geometry.MaxVertices = So->PointGsLayout.MaxVertices;
            Cmd->GsSo.Geometry.OutputPrimitive = So->PointGsLayout.OutputPrimitive;
            Cmd->GsSo.Geometry.InputVertices = So->PointGsLayout.InputVertices;
            Cmd->GsSo.Geometry.Instances = So->PointGsLayout.Instances;
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress),
                            GsVar->hCodeAllocation, 0, FALSE);
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.GsCopyVs.CodeAddress),
                            CopyVar->hCodeAllocation, 0, FALSE);
            Ps4AddPatchAddr(Dev, CmdOff,
                            FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress),
                            Dev->hPointGsRing, 0, TRUE);
            GsVar->LastQueuedBatch = Dev->CurrentBatch;
            CopyVar->LastQueuedBatch = Dev->CurrentBatch;
            Dev->PointGsRingBatch = Dev->CurrentBatch;
        }
        Dev->SoBatchQueued = TRUE;
    }

    /* Pixel Shader */
    if (PsVar != NULL)
    {
        UINT PsParams = PsInputCount;

        Cmd->Ps.CodeSizeBytes = PsVar->CodeSizeBytes;
        Cmd->Ps.PgmRsrc1 = PsVar->PgmRsrc1;
        Cmd->Ps.PgmRsrc2 = PsVar->PgmRsrc2;
        Cmd->Ps.ParamCount = PsParams;
        Cmd->Ps.PsInputEna = PsVar->PsInputEna;
        Cmd->Ps.Mrt0Export = PsVar->Mrt0Export;

        for (i = 0; i < PsParams; ++i)
        {
            PULONG Control = i < PS4_3D_MAX_INTERP_PARAMS
                ? &Cmd->Ps.PsInputCntl[i] : &Cmd->Vs.PsInputCntlUpper[i - PS4_3D_MAX_INTERP_PARAMS];
            *Control = PsInputControls[i];
        }

        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress),
                        PsVar->hCodeAllocation, 0, FALSE);
        PsVar->LastQueuedBatch = Dev->CurrentBatch;
    }

    /* Vertex Buffers 0..PS4_3D_MAX_VBS-1 */
    for (i = 0; i < PS4_3D_MAX_WDDM_VBS; ++i)
    {
        const PS4_D3D11_VERTEX_STREAM *Stream = &Streams[i];
        PS4_D3D11_RESOURCE *Vb = Stream->Resource;
        if (Vb != NULL && Vb->hAllocation != 0 && Stream->Offset < Vb->TotalAllocBytes)
        {
            UINT Off = Stream->Offset;
            PS4_3D_BUFFER_BINDING *Binding = Ps4WddmVbMutable(Cmd, i);
            Binding->ByteSize = (Vb->ByteSize > Off) ? (Vb->ByteSize - Off) : 0;
            Binding->Stride = Stream->Stride;
            if (i >= PS4_3D_MAX_VBS)
                Cmd->Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
            Ps4AddPatchAddr(Dev, CmdOff, PS4_3D_VB_PATCH_OFFSET(i) +
                            FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
                            Vb->hAllocation, Off, FALSE);
            Ps4MarkResourceQueued(Dev, Vb);
        }
    }

    /* VS Constant Buffers 0..PS4_3D_MAX_VS_CBS-1 */
    for (i = 0; i < PS4_3D_MAX_VS_CBS; ++i)
    {
        PS4_DRAW_CB Cb;

        Ps4ResolveDrawCb(Dev->VsConstantBuffers, Dev->VsConstantFirst, Dev->VsConstantCount,
                         VsVar->CbSlots[i], &Cb);
        Ps4EmitDrawCb(Dev, CmdOff, &Cmd->VsCbs[i], FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs) +
                      i * sizeof(PS4_3D_BUFFER_BINDING), &Cb);
    }

    /* PS Constant Buffers 0..PS4_3D_MAX_PS_CBS-1 */
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
    {
        PS4_DRAW_CB Cb;

        Ps4ResolveDrawCb(Dev->PsConstantBuffers, Dev->PsConstantFirst, Dev->PsConstantCount,
                         PsVar ? PsVar->CbSlots[i] : PS4_GCN_UNUSED_BINDING, &Cb);
        Ps4EmitDrawCb(Dev, CmdOff, &Cmd->PsCbs[i], FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs) +
                      i * sizeof(PS4_3D_BUFFER_BINDING), &Cb);
    }

    /* V7 uses the original per-stage physical SRV slots, but still shares samplers. */
    if (SeparateSrvs)
        Ps4EmitSeparateDrawSrvs(Dev, Cmd, CmdOff, SplitVs, SplitPs);
    for (i = 0; !SeparateSrvs && i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        UINT VsSlot = PrivateVsSrvs ? PS4_GCN_UNUSED_BINDING : VsVar->SrvSlots[i];
        UINT PsSlot = PsVar ? PsVar->SrvSlots[i] : PS4_GCN_UNUSED_BINDING;

        Ps4EmitDrawSrv(Dev, Cmd, CmdOff, i,
                       VsSlot != PS4_GCN_UNUSED_BINDING ? Dev->VsSrvs[VsSlot] :
                       PsSlot != PS4_GCN_UNUSED_BINDING ? Dev->PsSrvs[PsSlot] : NULL);
    }

    for (i = 0; i < PS4_3D_MAX_PS_SAMPLERS; ++i)
    {
        UINT VsSlot = VsVar->SamplerSlots[i];
        UINT PsSlot = PsVar ? PsVar->SamplerSlots[i] : PS4_GCN_UNUSED_BINDING;
        const PS4_D3D11_SAMPLER_STATE *VsSamp =
            VsSlot != PS4_GCN_UNUSED_BINDING ? Dev->VsSamplers[VsSlot] : NULL;
        const PS4_D3D11_SAMPLER_STATE *PsSamp =
            PsSlot != PS4_GCN_UNUSED_BINDING ? Dev->PsSamplers[PsSlot] : NULL;
        Cmd->VsSamplers[i] = VsSamp ? VsSamp->Desc : Dev->DefaultSamplerState.Desc;
        Cmd->PsSamplers[i] = PsSamp ? PsSamp->Desc : Dev->DefaultSamplerState.Desc;
    }
    if (GsDescriptors)
        Ps4EmitGsBindings(Dev, Cmd, CmdOff, GsBindings);
    if (Tess)
        Ps4EmitTessBindings(Dev, Cmd, CmdOff, TessTables, MappedBindings);
    if (ExtBindings != 0)
        Ps4EmitExtSrvs(Dev, Cmd, CmdOff, ExtSrvs, ARRAYSIZE(ExtSrvs));
    Ps4EmitScratchRing(Dev, Cmd, CmdOff, ScratchBytes);
    Ps4EmitPsUavs(Dev, Cmd, CmdOff, FirstPsUav, PsUavCount, PsUavBindings, PsUavOffsets);
    if (PsCounterCount != 0U)
        Ps4EmitPsUavCounters(Dev, Cmd, CmdOff, PsVar->UsedUavCounterMask);
    if (TakeOcclusion)
        Ps4RecordQuerySample(Dev, &Dev->Occlusion, Cmd, CmdOff, PsVar != NULL);
    if (TakePipelineStats)
        Ps4RecordQuerySample(Dev, &Dev->PipelineStats, Cmd, CmdOff, PsVar != NULL);
    if (TakeSoStats)
        Ps4RecordQuerySample(Dev, &Dev->SoStats, Cmd, CmdOff, PsVar != NULL);
    Ps4PatchDrawPredicate(Dev, Predicate, Cmd, CmdOff);

    Dev->CommandOffset += Cmd->Size;
    if (Slice != 0U)
        return; /* The first record has counted the draw. */
    Dev->TotalDraws++;
    if (!IsIndirect && !DrawAuto)
    {
        Dev->TotalVertices += (UINT64)VertexOrIndexCount * (UINT64)InstanceCount;
        Dev->TotalPrimitives += (UINT64)(Tess ?
                                VertexOrIndexCount / Dev->Hs->AdvancedInfo.InputControlPoints :
                                Ps4PrimitiveCountFromVertices(Topology, VertexOrIndexCount)) *
                                (UINT64)InstanceCount;
    }
}

/* A draw without stream output: one record, or one for each layer of the targets. */
static VOID
Ps4EmitDrawSlices(
    PS4_D3D11_DEVICE *Dev, BOOL Indexed, UINT Count, UINT InstanceCount, UINT Start,
    INT BaseVertex, UINT StartInstance, PS4_D3D11_RESOURCE *IndirectBuf, UINT IndirectOffset)
{
    const UINT Passes = Ps4SlicePasses(Dev);
    UINT i;

    for (i = 0; i < max(Passes, 1U); ++i)
    {
        Dev->SlicePass = Passes != 0 ? i + 1U : 0U;
        Ps4EmitDrawRecord(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                          IndirectBuf, IndirectOffset);
    }
    Dev->SlicePass = 0;
}

/* A draw that another way can replace: FALSE, and no error, if one record cannot carry it. */
static BOOL
Ps4TryDrawRecord(
    PS4_D3D11_DEVICE *Dev, BOOL Indexed, UINT Count, UINT InstanceCount, UINT Start,
    INT BaseVertex, UINT StartInstance, PS4_D3D11_RESOURCE *IndirectBuf, UINT IndirectOffset)
{
    Dev->TrialDraw = TRUE;
    Dev->TrialFailed = FALSE;
    Ps4EmitDrawRecord(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                      IndirectBuf, IndirectOffset);
    Dev->TrialDraw = FALSE;
    return !Dev->TrialFailed;
}

static BOOL
Ps4OutputsPosition(const PS4_D3D11_SHADER *Shader)
{
    UINT i;

    for (i = 0; i < Shader->OutputSigCount; ++i)
        if (Shader->OutputSig[i].SystemValue == PS4_SV_POSITION)
            return TRUE;
    return Shader->OutputSigCount == 0; /* Unknown. */
}

/* A rasterized draw with stream output takes one record if it can. Otherwise one writes the
 * buffers, and one without stream output rasterizes. */
static VOID
Ps4EmitDrawRecords(
    PS4_D3D11_DEVICE *Dev,
    BOOL Indexed,
    UINT Count,
    UINT InstanceCount,
    UINT Start,
    INT BaseVertex,
    UINT StartInstance,
    PS4_D3D11_RESOURCE *IndirectBuf,
    UINT IndirectOffset)
{
    PS4_D3D11_SHADER *So;
    PS4_D3D11_SHADER *Raster = NULL;
    BOOL Written;

    if (Dev->Vs == NULL || !Ps4SoRasterizes(Dev))
    {
        Ps4EmitDrawSlices(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                          IndirectBuf, IndirectOffset);
        return;
    }
    So = Dev->Gs;
    if (Ps4SoActiveSlots(Dev, So) != 0)
    {
        if (Ps4TryDrawRecord(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                             IndirectBuf, IndirectOffset))
            return;
        Dev->SoHalfDraw = TRUE;
        Written = Ps4TryDrawRecord(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                                   IndirectBuf, IndirectOffset);
        Dev->SoHalfDraw = FALSE;
        if (!Written)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
    }
    if (!Ps4OutputsPosition(So->IsSoGeometry ? So : Dev->Ds ? Dev->Ds : Dev->Vs))
        return;
    if (So->IsSoGeometry)
    {
        Raster = Ps4GetSoRasterGs(Dev, So);
        if (Raster == NULL)
            return;
    }
    Dev->Gs = Raster;
    Ps4EmitDrawSlices(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                      IndirectBuf, IndirectOffset);
    Dev->Gs = So;
}

static VOID
Ps4EmitDraw(
    PS4_D3D11_DEVICE *Dev,
    BOOL Indexed,
    UINT Count,
    UINT InstanceCount,
    UINT Start,
    INT BaseVertex,
    UINT StartInstance,
    PS4_D3D11_RESOURCE *IndirectBuf,
    UINT IndirectOffset)
{
    LONGLONG Started;

    if (Dev == NULL)
        return;
    Ps4UmdStatsAdd(PS4_UMD_STAT_DRAWS, 1);
    Started = Ps4UmdStatsLockBegin();
    Ps4EmitDrawRecords(Dev, Indexed, Count, InstanceCount, Start, BaseVertex, StartInstance,
                       IndirectBuf, IndirectOffset);
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_DRAW_MICROSECONDS, Started);
}

static VOID APIENTRY
Ps4Draw(D3D10DDI_HDEVICE hDevice, UINT VertexCount, UINT StartVertexLocation)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                FALSE, VertexCount, 1, StartVertexLocation, 0, 0, NULL, 0);
}

static VOID APIENTRY
Ps4DrawIndexed(
    D3D10DDI_HDEVICE hDevice,
    UINT IndexCount,
    UINT StartIndexLocation,
    INT BaseVertexLocation)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                TRUE, IndexCount, 1, StartIndexLocation, BaseVertexLocation, 0, NULL, 0);
}

static VOID APIENTRY
Ps4DrawInstanced(
    D3D10DDI_HDEVICE hDevice,
    UINT VertexCountPerInstance,
    UINT InstanceCount,
    UINT StartVertexLocation,
    UINT StartInstanceLocation)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                FALSE, VertexCountPerInstance, InstanceCount,
                StartVertexLocation, 0, StartInstanceLocation, NULL, 0);
}

static VOID APIENTRY
Ps4DrawIndexedInstanced(
    D3D10DDI_HDEVICE hDevice,
    UINT IndexCountPerInstance,
    UINT InstanceCount,
    UINT StartIndexLocation,
    INT BaseVertexLocation,
    UINT StartInstanceLocation)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                TRUE, IndexCountPerInstance, InstanceCount,
                StartIndexLocation, BaseVertexLocation, StartInstanceLocation, NULL, 0);
}

/* Reads how much stream output has written and draws that many vertices. */
static VOID
Ps4DrawAutoCounted(PS4_D3D11_DEVICE *Dev, PS4_D3D11_RESOURCE *Buffer)
{
    const ULONG *Cursor;
    ULONG Filled;
    HRESULT Hr = Ps4FlushIfResourceQueued(Dev, Buffer, PS4_UMD_STAT_FLUSH_CPU);

    if (SUCCEEDED(Hr))
        Hr = Dev->SoWriteError;
    if (SUCCEEDED(Hr))
        Hr = Ps4LockAllocation(Dev, Buffer->hSoCursor, TRUE, FALSE, FALSE, FALSE, (VOID **)&Cursor);
    if (FAILED(Hr))
    {
        Ps4SetError(Dev, Hr);
        return;
    }
    Filled = min(*Cursor, Buffer->ByteSize);
    Ps4UnlockAllocation(Dev, Buffer->hSoCursor);
    if (Filled > Dev->VertexOffsets[0])
        Ps4EmitDraw(Dev, FALSE, (Filled - Dev->VertexOffsets[0]) / Dev->VertexStrides[0], 1, 0, 0, 0, NULL, 0);
}

static VOID APIENTRY
Ps4DrawAuto(D3D10DDI_HDEVICE hDevice)
{
    PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Buffer;
    BOOL Drawn = FALSE;

    if (!Dev)
        return;
    if (!Dev->HasPrivateSo)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (FAILED(Dev->SoWriteError))
    {
        Ps4SetError(Dev, Dev->SoWriteError);
        return;
    }
    Buffer = Dev->VertexBuffers[0];
    if (!Buffer || !Dev->VertexStrides[0])
        return;
    if (Buffer->IsMapped)
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    /* The filled size of a buffer that no stream output has written is zero. */
    if (!Buffer->hSoCursor || !Buffer->SoStrideBytes || Dev->VertexOffsets[0] >= Buffer->ByteSize)
        return;
    /* The GPU counts the vertices if the DrawAuto record can carry the draw. */
    if (Dev->HasPrivateDrawAuto && !Dev->Gs && !(Dev->VertexStrides[0] & 3U) &&
        Dev->VertexStrides[0] <= PS4_3D_DRAW_AUTO_MAX_STRIDE && !(Dev->VertexOffsets[0] & 3U))
    {
        Dev->DrawAutoSource = Buffer;
        Drawn = Ps4TryDrawRecord(Dev, FALSE, 1, 1, 0, 0, 0, NULL, 0);
        Dev->DrawAutoSource = NULL;
    }
    if (!Drawn)
        Ps4DrawAutoCounted(Dev, Buffer);
}

static VOID APIENTRY
Ps4DrawInstancedIndirect(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hBufferForArgs,
    UINT AlignedByteOffsetForArgs)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                FALSE, 0, 0, 0, 0, 0,
                (PS4_D3D11_RESOURCE *)hBufferForArgs.pDrvPrivate,
                AlignedByteOffsetForArgs);
}

static VOID APIENTRY
Ps4DrawIndexedInstancedIndirect(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hBufferForArgs,
    UINT AlignedByteOffsetForArgs)
{
    Ps4EmitDraw((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                TRUE, 0, 0, 0, 0, 0,
                (PS4_D3D11_RESOURCE *)hBufferForArgs.pDrvPrivate,
                AlignedByteOffsetForArgs);
}

static VOID APIENTRY
Ps4Flush(D3D10DDI_HDEVICE hDevice)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev != NULL)
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_API, Dev->CommandOffset != 0);
        (VOID)Ps4FlushCommandBuffer(Dev);
    }
}

/* ============================================================================
 * Queries
 * ============================================================================ */

/* Output streams that a stream-output query covers, or 0 for other queries. The
 * overflow predicate without a stream covers every buffer (D3D11_QUERY in the
 * Windows SDK); the statistics without one are those of stream 0. */
static UINT
Ps4SoQueryStreams(D3D10DDI_QUERY Type)
{
    switch (Type)
    {
        case D3D10DDI_QUERY_STREAMOVERFLOWPREDICATE:
            return 15U;
        case D3D10DDI_QUERY_STREAMOUTPUTSTATS:
        case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM0:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM0:
            return 1U;
        case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM1:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM1:
            return 2U;
        case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM2:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM2:
            return 4U;
        case D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM3:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM3:
            return 8U;
        default:
            return 0U;
    }
}

static BOOL
Ps4IsSoOverflowQuery(D3D10DDI_QUERY Type)
{
    switch (Type)
    {
        case D3D10DDI_QUERY_STREAMOVERFLOWPREDICATE:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM0:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM1:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM2:
        case D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM3:
            return TRUE;
        default:
            return FALSE;
    }
}

static BOOL
Ps4QueryTypeSupported(const PS4_D3D11_DEVICE *Dev, D3D10DDI_QUERY Type)
{
    switch (Type)
    {
        case D3D10DDI_QUERY_EVENT:
        case D3D10DDI_QUERY_OCCLUSION:
        case D3D10DDI_QUERY_OCCLUSIONPREDICATE:
        case D3D10DDI_QUERY_TIMESTAMP:
        case D3D10DDI_QUERY_TIMESTAMPDISJOINT:
        case D3D10DDI_QUERY_PIPELINESTATS:
        case D3D11DDI_QUERY_PIPELINESTATS:
            return TRUE;
        default:
            return Dev->HasSoStats && Ps4SoQueryStreams(Type) != 0U;
    }
}

static BOOL
Ps4IsOcclusionQuery(const PS4_D3D11_QUERY *Query)
{
    return Query->Type == D3D10DDI_QUERY_OCCLUSION ||
           Query->Type == D3D10DDI_QUERY_OCCLUSIONPREDICATE;
}

static BOOL
Ps4IsBatchFencedQuery(const PS4_D3D11_DEVICE *Dev, const PS4_D3D11_QUERY *Query)
{
    switch (Query->Type)
    {
        case D3D10DDI_QUERY_EVENT:
        case D3D10DDI_QUERY_TIMESTAMPDISJOINT:
        case D3D10DDI_QUERY_PIPELINESTATS:
        case D3D11DDI_QUERY_PIPELINESTATS:
            return TRUE;
        case D3D10DDI_QUERY_TIMESTAMP:
            return Dev->ExperimentalTimestampHz == 0;
        default:
            return FALSE;
    }
}

static PS4_D3D11_QUERY_STREAM *
Ps4GetQueryStream(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_QUERY *Query)
{
    if (Ps4IsOcclusionQuery(Query))
        return &Dev->Occlusion;
    if (Dev->ExperimentalTimestampHz && Query->Type == D3D10DDI_QUERY_TIMESTAMP)
        return &Dev->Timestamps;
    if (Dev->HasHardwarePipelineStats &&
        (Query->Type == D3D10DDI_QUERY_PIPELINESTATS || Query->Type == D3D11DDI_QUERY_PIPELINESTATS))
        return &Dev->PipelineStats;
    if (Dev->HasSoStats && Ps4SoQueryStreams(Query->Type))
        return &Dev->SoStats;
    return NULL;
}

static VOID
Ps4UnlinkSampleQuery(PS4_D3D11_QUERY_STREAM *Stream, PS4_D3D11_QUERY *Query)
{
    PS4_D3D11_QUERY **Link;

    for (Link = &Stream->Queries; *Link != NULL; Link = &(*Link)->NextSampleQuery)
    {
        if (*Link == Query)
        {
            *Link = Query->NextSampleQuery;
            Query->NextSampleQuery = NULL;
            Ps4TrimQueryPages(Stream);
            break;
        }
    }
}

static BOOLEAN
Ps4AccumulatePipelineStats(
    PS4_3D_PIPELINE_SNAPSHOT *Total,
    const PS4_3D_PIPELINE_RESULT *Result,
    BOOLEAN NoPixelShader)
{
    PS4_3D_PIPELINE_SNAPSHOT Sum = *Total;

#define PS4_ACCUMULATE_STAT(Field) \
    if (Result->Before.Field == ~0ULL || Result->After.Field == ~0ULL) \
        return FALSE; \
    Sum.Field += Result->After.Field - Result->Before.Field
    PS4_ACCUMULATE_STAT(PsInvocations);
    PS4_ACCUMULATE_STAT(ClipPrimitives);
    PS4_ACCUMULATE_STAT(ClipInvocations);
    PS4_ACCUMULATE_STAT(VsInvocations);
    PS4_ACCUMULATE_STAT(GsInvocations);
    PS4_ACCUMULATE_STAT(GsPrimitives);
    PS4_ACCUMULATE_STAT(IaPrimitives);
    PS4_ACCUMULATE_STAT(IaVertices);
    PS4_ACCUMULATE_STAT(HsInvocations);
    PS4_ACCUMULATE_STAT(DsInvocations);
    PS4_ACCUMULATE_STAT(CsInvocations);
#undef PS4_ACCUMULATE_STAT
    /* A hardware dummy PS can run for depth-only draws with no API PS. */
    if (NoPixelShader)
        Sum.PsInvocations = Total->PsInvocations;
    *Total = Sum;
    return TRUE;
}

/* A draw without a stream leaves its counts at zero. */
static BOOL
Ps4AccumulateSoStats(PS4_D3D11_QUERY *Query, const PS4_3D_SO_STATS_RESULT *Result, UINT Sampled)
{
    UINT Stream;

    Sampled &= Ps4SoQueryStreams(Query->Type);
    for (Stream = 0; Stream < 4U; ++Stream)
    {
        ULONGLONG Written, Needed;

        if (!(Sampled & (1U << Stream)))
            continue;
        if (!Ps4WddmSoStatsCounts(Result, Stream, &Written, &Needed))
            return FALSE;
        Query->SoWritten += Written;
        Query->SoNeeded += Needed;
    }
    return TRUE;
}

static BOOL
Ps4QueryPageSlice(const PS4_D3D11_QUERY_PAGE *Page, UINT64 First, UINT64 End, UINT *Offset, UINT *Count)
{
    UINT64 Index, Available;

    if (First >= End || First < Page->FirstSample)
        return FALSE;
    Index = First - Page->FirstSample;
    if (Index >= Page->Count)
        return FALSE;
    Available = Page->Count - Index;
    *Offset = (UINT)Index;
    *Count = (UINT)((End - First < Available) ? End - First : Available);
    return TRUE;
}

static HRESULT
Ps4ReadQuerySamples(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY_STREAM *Stream,
                    PS4_D3D11_QUERY *Query, BOOL DoNotFlush, BOOL Wait)
{
    PS4_D3D11_QUERY_PAGE *Page;
    UINT64 FirstSample = Query->FirstSample;
    HRESULT Hr = Query->SampleError;
    BOOL Pipeline = Stream == &Dev->PipelineStats;
    BOOL Timestamp = Stream == &Dev->Timestamps;

    if (!Query->Ended)
        return PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
    if (FirstSample == Query->EndSample)
        return Hr;

    if (SUCCEEDED(Hr))
    {
        for (Page = Stream->Head;
             Page != NULL && Query->FirstSample < Query->EndSample;
             Page = Page->Next)
        {
            VOID *Data = NULL;
            UINT64 Samples = 0;
            UINT Offset, Count, i;

            if (Page->FirstSample > Query->FirstSample)
                break;
            if (!Ps4QueryPageSlice(Page, Query->FirstSample, Query->EndSample, &Offset, &Count))
                continue;

            if (Page->Batch == Dev->CurrentBatch)
            {
                if (DoNotFlush)
                    goto Pending;
                Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_QUERY, Dev->CommandOffset != 0);
                Hr = Ps4FlushCommandBuffer(Dev);
                if (FAILED(Hr))
                    break;
            }

            Hr = Page->Error;
            if (FAILED(Hr))
                break;

            Hr = Ps4LockAllocation(Dev, Page->Allocation, TRUE, FALSE, !Wait, FALSE, &Data);
            if (Ps4IsWasStillDrawing(Hr))
                goto Pending;
            if (FAILED(Hr))
                break;

            if (Data == NULL)
                Hr = E_FAIL;

            for (i = 0; SUCCEEDED(Hr) && i < Count; ++i)
            {
                UINT Index = Offset + i;
                const PS4_3D_OCCLUSION_RESULT *Result;
                BOOL AnyBackend = FALSE;
                UINT Rb;

                if (Pipeline)
                {
                    if (!Ps4AccumulatePipelineStats(&Query->PipelineTotals,
                              &((const PS4_3D_PIPELINE_RESULT *)Data)[Index],
                              (Page->NoPixelShaderSamples & (1U << Index)) != 0))
                        Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                    continue;
                }
                if (Timestamp)
                {
                    Query->GpuTimestamp = ((const UINT64 *)Data)[Index];
                    if (Query->GpuTimestamp == ~0ULL)
                        Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                    continue;
                }
                if (Stream == &Dev->SoStats)
                {
                    if (!Ps4AccumulateSoStats(Query, &((const PS4_3D_SO_STATS_RESULT *)Data)[Index],
                                              Page->SoStreams[Index]))
                        Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                    continue;
                }
                Result = &((const PS4_3D_OCCLUSION_RESULT *)Data)[Index];
                for (Rb = 0; Rb < PS4_3D_OCCLUSION_MAX_RBS; Rb++)
                {
                    UINT64 Start = Result->Counters[Rb][0];
                    UINT64 End = Result->Counters[Rb][1];
                    if (Start == 0 && End == 0)
                        continue; /* Disabled render backends do not write. */
                    if ((Start & End & PS4_3D_OCCLUSION_VALID) == 0)
                    {
                        Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                        break;
                    }
                    Samples += (End - Start) & (PS4_3D_OCCLUSION_VALID - 1);
                    AnyBackend = TRUE;
                }
                if (!AnyBackend)
                    Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            }

            Ps4UnlockAllocation(Dev, Page->Allocation);
            if (FAILED(Hr))
                break;

            Query->SamplesPassed += Samples;
            Query->FirstSample += Count;
        }

        if (SUCCEEDED(Hr) && Query->FirstSample != Query->EndSample)
            Hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    /* A failed submission dropped its commands; polling cannot recover them. */
    if (Ps4IsWasStillDrawing(Hr))
        Hr = E_FAIL;
    Query->SampleError = Hr;
    Query->FirstSample = Query->EndSample;
    Ps4UnlinkSampleQuery(Stream, Query);
    return Hr;

Pending:
    if (FirstSample != Query->FirstSample)
        Ps4TrimQueryPages(Stream);
    return PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
}

static SIZE_T APIENTRY
Ps4CalcPrivateQuerySize(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEQUERY *pCreateQuery)
{
    (VOID)hDevice;
    (VOID)pCreateQuery;
    return sizeof(PS4_D3D11_QUERY);
}

static VOID APIENTRY
Ps4CreateQuery(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEQUERY *pCreateQuery,
    D3D10DDI_HQUERY hQuery,
    D3D10DDI_HRTQUERY hRTQuery)
{
    PS4_D3D11_QUERY *Q = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    (VOID)hRTQuery;

    if (Q == NULL || pCreateQuery == NULL)
        return;

    ZeroMemory(Q, sizeof(*Q));
    Q->Type = pCreateQuery->Query;
    Q->MiscFlags = pCreateQuery->MiscFlags;
    if (!Ps4QueryTypeSupported(Dev, Q->Type))
        Ps4SetError(Dev, E_NOTIMPL);
}

static VOID APIENTRY
Ps4DestroyQuery(D3D10DDI_HDEVICE hDevice, D3D10DDI_HQUERY hQuery)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY *Q = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;
    PS4_D3D11_QUERY_STREAM *Stream;

    if (Dev == NULL || Q == NULL)
        return;

    if (Dev->PredicationQuery == Q)
        Dev->PredicationQuery = NULL;
    if (Dev->PredicateSkipQuery == Q)
        Dev->PredicateSkipQuery = NULL;
    if (Q->PredicateAllocation)
    {
        if (Q->PredicateBatch == Dev->CurrentBatch && Dev->CommandOffset)
        {
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DESTROY, 1);
            (VOID)Ps4FlushCommandBuffer(Dev);
        }
        Ps4DeallocateStandalone(Dev, Q->PredicateAllocation);
    }
    Ps4ReleaseEventBatch(Dev, Q->EventBatch);
    Stream = Ps4GetQueryStream(Dev, Q);
    if (Stream != NULL)
    {
        if (Q->Active)
            Stream->ActiveQueries--;
        Ps4UnlinkSampleQuery(Stream, Q);
    }
}

/* FALSE if the kernel driver does not know the query or this size of it. */
static BOOL
Ps4QueryKernelCounters(
    PS4_D3D11_DEVICE *Dev,
    ULONG Op,
    PS4GPU_ESCAPE_HEADER *Query,
    UINT Size)
{
    D3DDDICB_ESCAPE Escape = {0};

    ZeroMemory(Query, Size);
    Query->Magic = PS4GPU_ESCAPE_MAGIC;
    Query->Op = Op;
    Query->Size = Size;
    Query->AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Escape.hDevice = Dev->hRTDevice.handle;
    Escape.pPrivateDriverData = Query;
    Escape.PrivateDriverDataSize = Size;
    return SUCCEEDED(Dev->KTCallbacks.pfnEscapeCb(Dev->Adapter->hRTAdapter.handle, &Escape)) &&
           Query->Status == 0;
}

/* How often the GFX engine was reset. FALSE if the kernel driver cannot tell. */
static BOOL
Ps4ReadGfxResets(PS4_D3D11_DEVICE *Dev, ULONG *Resets)
{
    PS4GPU_ESCAPE_QUERY_WDDM_STATE State;

    if (Dev->KTCallbacks.pfnEscapeCb == NULL ||
        !Ps4QueryKernelCounters(Dev, PS4GPU_ESCAPE_OP_QUERY_WDDM_STATE, &State.Header, sizeof(State)) ||
        State.Version < 3U)
        return FALSE;
    *Resets = State.GfxEngineResets;
    return TRUE;
}

/* The counter runs from a fixed clock, so only a reset since Begin can break it. */
static BOOL
Ps4GpuClockDisjoint(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_QUERY *Query)
{
    ULONG Resets;

    return !Query->StartResetsKnown || !Ps4ReadGfxResets(Dev, &Resets) || Resets != Query->StartResets;
}

static VOID APIENTRY
Ps4QueryBegin(D3D10DDI_HDEVICE hDevice, D3D10DDI_HQUERY hQuery)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY *Q = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;
    PS4_D3D11_QUERY_STREAM *Stream;

    if (Dev == NULL || Q == NULL)
        return;
    if (!Ps4QueryTypeSupported(Dev, Q->Type))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (Dev->PredicationQuery == Q || Dev->PredicateSkipQuery == Q)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    Stream = Ps4GetQueryStream(Dev, Q);
    if (Stream == &Dev->Timestamps)
        return; /* Timestamp is End-only. */
    if (Stream != NULL)
    {
        BOOL WasActive = Q->Active;

        if (!Q->Active)
        {
            Ps4UnlinkSampleQuery(Stream, Q);
            Q->NextSampleQuery = Stream->Queries;
            Stream->Queries = Q;
            Stream->ActiveQueries++;
        }
        Q->FirstSample = Stream->Samples;
        Q->EndSample = Stream->Samples;
        Q->FirstMissed = Stream->Missed;
        Q->Missed = FALSE;
        Q->SamplesPassed = 0;
        Q->SoWritten = Q->SoNeeded = 0;
        Q->SampleError = S_OK;
        ZeroMemory(&Q->PipelineTotals, sizeof(Q->PipelineTotals));
        if (WasActive)
            Ps4TrimQueryPages(Stream);
    }

    Q->Active = TRUE;
    Q->Ended = FALSE;
    Q->PredicateReady = FALSE;
    Q->StartVertices = Dev->TotalVertices;
    Q->StartPrimitives = Dev->TotalPrimitives;
    Q->StartCsInvocations = Dev->TotalCsInvocations;
    if (Dev->ExperimentalTimestampHz && Q->Type == D3D10DDI_QUERY_TIMESTAMPDISJOINT)
    {
        Q->StartResetsKnown = Ps4ReadGfxResets(Dev, &Q->StartResets);
        Q->DisjointKnown = FALSE;
    }
}

static HRESULT
Ps4QueuePredicateResult(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY *Q)
{
    PS4_D3D11_QUERY_PAGE *Page = Dev->Occlusion.Head;
    UINT64 Next = Q->FirstSample;
    BOOL Accumulate = FALSE;
    HRESULT Hr = Q->SampleError;

    if (FAILED(Hr))
        return Hr;
    if (Next > Q->EndSample)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (!Q->PredicateAllocation)
    {
        Hr = Ps4AllocateStandaloneLinear(Dev, PS4_D3D11_PAGE_SIZE, &Q->PredicateAllocation, NULL);
        if (FAILED(Hr))
            return Hr;
    }
    do
    {
        UINT Offset = 0, Count = 0, CmdOff;
        PS4_WDDM_3D_CMD *Cmd;

        if (Next != Q->EndSample)
        {
            while (Page && Page->FirstSample <= Next &&
                   !Ps4QueryPageSlice(Page, Next, Q->EndSample, &Offset, &Count))
                Page = Page->Next;
            if (!Page || !Count || Count > PS4_3D_OCCLUSION_REDUCE_MAX_RECORDS)
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            if (FAILED(Page->Error))
                return Page->Error;
        }
        if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd), Count ? 2U : 1U, Count ? 2U : 1U))
            return E_FAIL;
        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_REDUCE_OCCLUSION);
        Cmd->CopyWidth = Count;
        Cmd->CopyHeight = Accumulate ? PS4_3D_OCCLUSION_REDUCE_ACCUMULATE : 0U;
        if (Count)
        {
            Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
                            Page->Allocation, Offset * sizeof(PS4_3D_OCCLUSION_RESULT), FALSE);
            Page->PredicateReadBatch = Dev->CurrentBatch;
        }
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                        Q->PredicateAllocation, 0U, TRUE);
        Dev->CommandOffset += sizeof(*Cmd);
        Q->PredicateBatch = Dev->CurrentBatch;
        Accumulate = TRUE;
        Next += Count;
    } while (Next < Q->EndSample);
    Q->PredicateReady = TRUE;
    return S_OK;
}

static VOID APIENTRY
Ps4QueryEnd(D3D10DDI_HDEVICE hDevice, D3D10DDI_HQUERY hQuery)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY *Q = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;
    PS4_D3D11_QUERY_STREAM *Stream;

    if (Dev == NULL || Q == NULL)
        return;
    if (!Ps4QueryTypeSupported(Dev, Q->Type))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    Stream = Ps4GetQueryStream(Dev, Q);
    if (Stream == &Dev->Timestamps)
    {
        PS4_WDDM_3D_CMD *Cmd;
        UINT CmdOff;

        Ps4UnlinkSampleQuery(Stream, Q);
        Q->Active = FALSE;
        Q->Ended = TRUE;
        Q->FirstSample = Q->EndSample = Stream->Samples;
        if (!Ps4EnsureCommandSpace(Dev, sizeof(*Cmd), 1U, 1U))
        {
            Q->SampleError = E_FAIL;
            Ps4SetError(Dev, Q->SampleError);
            return;
        }
        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, PS4_3D_OP_TIMESTAMP);
        Q->SampleError = Ps4RecordQuerySample(Dev, Stream, Cmd, CmdOff, FALSE);
        if (FAILED(Q->SampleError))
            return;
        Q->EndSample = Stream->Samples;
        Q->NextSampleQuery = Stream->Queries;
        Stream->Queries = Q;
        Dev->CommandOffset += sizeof(*Cmd);
        return;
    }
    if (Stream != NULL && Q->Active)
    {
        Stream->ActiveQueries--;
        Q->EndSample = Stream->Samples;
        Q->Missed = Q->FirstMissed != Stream->Missed;
        if (Q->FirstSample == Q->EndSample)
        {
            Q->Active = FALSE;
            Ps4UnlinkSampleQuery(Stream, Q);
        }
    }

    if (Dev->HasGpuPredication && Q->Type == D3D10DDI_QUERY_OCCLUSIONPREDICATE &&
        (Q->Active || !Q->Ended) && !Q->Missed)
    {
        if (FAILED(Ps4QueuePredicateResult(Dev, Q)))
            OutputDebugStringA("ps4d3d11: the CPU reads this predicate\n");
    }
    if (Q->Active)
        Q->EndCsInvocations = Dev->TotalCsInvocations;
    Q->Active = FALSE;
    Q->Ended = TRUE;
    Q->EndVertices = Dev->TotalVertices;
    Q->EndPrimitives = Dev->TotalPrimitives;
    if (Q->Type == D3D10DDI_QUERY_TIMESTAMP)
        QueryPerformanceCounter(&Q->Timestamp);

    if (Ps4IsBatchFencedQuery(Dev, Q))
    {
        Ps4ReleaseEventBatch(Dev, Q->EventBatch);
        Q->EventError = S_OK;
        if (Dev->CommandOffset > 0)
        {
            if (Dev->QueuedEventBatch == NULL)
                Q->EventError = Ps4AcquireEventBatch(Dev, &Dev->QueuedEventBatch);
            Q->EventBatch = Dev->QueuedEventBatch;
        }
        else
        {
            Q->EventError = Dev->LastEventError;
            Q->EventBatch = Dev->LastEventBatch;
        }
        if (Q->EventBatch != NULL)
            ++Q->EventBatch->References;
    }
}

static HRESULT
Ps4ReadQueryFence(PS4_D3D11_DEVICE *Dev, PS4_D3D11_QUERY *Query, BOOL DoNotFlush)
{
    PS4_D3D11_EVENT_BATCH *Batch = Query->EventBatch;
    HRESULT Hr = Query->EventError;

    if (!Query->Ended)
        return PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
    if (Batch != NULL)
    {
        if (Batch == Dev->QueuedEventBatch)
        {
            if (DoNotFlush)
                return PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
            Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_QUERY, Dev->CommandOffset != 0);
            Hr = Ps4FlushCommandBuffer(Dev);
            if (SUCCEEDED(Hr) && Batch == Dev->QueuedEventBatch)
                Hr = E_FAIL;
        }
        if (SUCCEEDED(Hr))
            Hr = Batch->Error;
        if (SUCCEEDED(Hr))
        {
            Hr = Ps4LockAllocation(Dev, Batch->Allocation, TRUE, FALSE, TRUE, FALSE, NULL);
            if (Ps4IsWasStillDrawing(Hr))
                return PS4_DXGI_DDI_ERR_WASSTILLDRAWING;
            if (SUCCEEDED(Hr))
                Ps4UnlockAllocation(Dev, Batch->Allocation);
        }
        Ps4ReleaseEventBatch(Dev, Batch);
        Query->EventBatch = NULL;
    }
    if (FAILED(Hr))
    {
        if (Hr != D3DDDIERR_DEVICEREMOVED)
            OutputDebugStringA("ps4d3d11: batch query fence lost\n");
        Query->EventError = D3DDDIERR_DEVICEREMOVED;
        return D3DDDIERR_DEVICEREMOVED;
    }
    return S_OK;
}

static VOID APIENTRY
Ps4QueryGetData(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HQUERY hQuery,
    VOID *pData,
    UINT DataSize,
    UINT Flags)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY *Q = (PS4_D3D11_QUERY *)hQuery.pDrvPrivate;
    BOOL DoNotFlush = ((Flags & D3D10_DDI_GET_DATA_DO_NOT_FLUSH) != 0);
    PS4_D3D11_QUERY_STREAM *Stream;

    if (Dev == NULL || Q == NULL)
        return;
    if (!Ps4QueryTypeSupported(Dev, Q->Type))
    {
        Ps4SetError(Dev, E_NOTIMPL);
        return;
    }

    if (Ps4IsBatchFencedQuery(Dev, Q))
    {
        HRESULT Hr = Ps4ReadQueryFence(Dev, Q, DoNotFlush);

        if (FAILED(Hr))
        {
            Ps4SetError(Dev, Hr);
            return;
        }
        if (Q->Type == D3D10DDI_QUERY_EVENT)
        {
            if (pData != NULL && DataSize >= sizeof(BOOL))
                *(BOOL *)pData = TRUE;
            return;
        }
    }

    Stream = Ps4GetQueryStream(Dev, Q);
    if (Stream != NULL)
    {
        HRESULT Hr = Ps4ReadQuerySamples(Dev, Stream, Q, DoNotFlush, FALSE);

        if (FAILED(Hr))
        {
            if (!Ps4IsWasStillDrawing(Hr) && Hr != D3DDDIERR_DEVICEREMOVED)
            {
                OutputDebugStringA("ps4d3d11: GPU query result lost\n");
                Hr = D3DDDIERR_DEVICEREMOVED;
            }
            Ps4SetError(Dev, Hr);
            return;
        }
        if (Stream == &Dev->Occlusion)
        {
            if (pData != NULL)
            {
                if (Q->Type == D3D10DDI_QUERY_OCCLUSION && DataSize >= sizeof(UINT64))
                    *(UINT64 *)pData = Ps4VisibleSamples(Q);
                else if (Q->Type == D3D10DDI_QUERY_OCCLUSIONPREDICATE && DataSize >= sizeof(BOOL))
                    *(BOOL *)pData = Ps4VisibleSamples(Q) != 0;
            }
            return;
        }
        if (Stream == &Dev->SoStats)
        {
            if (pData == NULL)
                return;
            if (Ps4IsSoOverflowQuery(Q->Type))
            {
                if (DataSize >= sizeof(BOOL))
                    *(BOOL *)pData = Q->SoWritten != Q->SoNeeded;
            }
            else if (DataSize >= sizeof(D3D10_DDI_QUERY_DATA_SO_STATISTICS))
            {
                D3D10_DDI_QUERY_DATA_SO_STATISTICS *Stats = (D3D10_DDI_QUERY_DATA_SO_STATISTICS *)pData;
                Stats->NumPrimitivesWritten = Q->SoWritten;
                Stats->PrimitivesStorageNeeded = Q->SoNeeded;
            }
            return;
        }
    }

    if (pData == NULL || DataSize == 0)
        return;

    switch (Q->Type)
    {
        case D3D10DDI_QUERY_TIMESTAMP:
            if (DataSize >= sizeof(UINT64))
                *(UINT64 *)pData = Dev->ExperimentalTimestampHz ? Q->GpuTimestamp : (UINT64)Q->Timestamp.QuadPart;
            break;

        case D3D10DDI_QUERY_TIMESTAMPDISJOINT:
            if (DataSize >= sizeof(D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT))
            {
                D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT *Out =
                    (D3D10_DDI_QUERY_DATA_TIMESTAMP_DISJOINT *)pData;
                LARGE_INTEGER Freq;
                if (Dev->ExperimentalTimestampHz)
                {
                    Out->Frequency = Dev->ExperimentalTimestampHz;
                    /* A reset after the first answer must not change the result. */
                    if (!Q->DisjointKnown)
                    {
                        Q->Disjoint = Ps4GpuClockDisjoint(Dev, Q);
                        Q->DisjointKnown = TRUE;
                    }
                    Out->Disjoint = Q->Disjoint;
                }
                else
                {
                    QueryPerformanceFrequency(&Freq);
                    Out->Frequency = Freq.QuadPart ? (UINT64)Freq.QuadPart : 10000000ULL;
                    Out->Disjoint = FALSE;
                }
            }
            break;

        case D3D10DDI_QUERY_PIPELINESTATS:
            if (DataSize >= sizeof(D3D10_DDI_QUERY_DATA_PIPELINE_STATISTICS))
            {
                D3D10_DDI_QUERY_DATA_PIPELINE_STATISTICS *Stats =
                    (D3D10_DDI_QUERY_DATA_PIPELINE_STATISTICS *)pData;
                const PS4_3D_PIPELINE_SNAPSHOT *Total = &Q->PipelineTotals;
                Stats->IAVertices = Stream ? Total->IaVertices : Q->EndVertices - Q->StartVertices;
                Stats->IAPrimitives = Stream ? Total->IaPrimitives : Q->EndPrimitives - Q->StartPrimitives;
                Stats->VSInvocations = Stream ? Total->VsInvocations : Stats->IAVertices;
                Stats->GSInvocations = Stream ? Total->GsInvocations : 0;
                Stats->GSPrimitives = Stream ? Total->GsPrimitives : 0;
                Stats->CInvocations = Stream ? Total->ClipInvocations : Stats->IAPrimitives;
                Stats->CPrimitives = Stream ? Total->ClipPrimitives : Stats->IAPrimitives;
                Stats->PSInvocations = Stream ? Total->PsInvocations : 0;
            }
            break;

        case D3D11DDI_QUERY_PIPELINESTATS:
            if (DataSize >= sizeof(D3D11_DDI_QUERY_DATA_PIPELINE_STATISTICS))
            {
                D3D11_DDI_QUERY_DATA_PIPELINE_STATISTICS *Stats =
                    (D3D11_DDI_QUERY_DATA_PIPELINE_STATISTICS *)pData;
                const PS4_3D_PIPELINE_SNAPSHOT *Total = &Q->PipelineTotals;
                Stats->IAVertices = Stream ? Total->IaVertices : Q->EndVertices - Q->StartVertices;
                Stats->IAPrimitives = Stream ? Total->IaPrimitives : Q->EndPrimitives - Q->StartPrimitives;
                Stats->VSInvocations = Stream ? Total->VsInvocations : Stats->IAVertices;
                Stats->GSInvocations = Stream ? Total->GsInvocations : 0;
                Stats->GSPrimitives = Stream ? Total->GsPrimitives : 0;
                Stats->CInvocations = Stream ? Total->ClipInvocations : Stats->IAPrimitives;
                Stats->CPrimitives = Stream ? Total->ClipPrimitives : Stats->IAPrimitives;
                Stats->PSInvocations = Stream ? Total->PsInvocations : 0;
                Stats->HSInvocations = Stream ? Total->HsInvocations : 0;
                Stats->DSInvocations = Stream ? Total->DsInvocations : 0;
                Stats->CSInvocations = Stream ? Total->CsInvocations : Q->EndCsInvocations - Q->StartCsInvocations;
            }
            break;

        default:
            ZeroMemory(pData, DataSize);
            break;
    }
}

/* ============================================================================
 * Format & Capability Queries
 * ============================================================================ */

/* gather4 reads what a sampler can filter: no integers, and no resource formats without a view. */
static BOOL
Ps4DxgiFormatHasGather(DXGI_FORMAT Format)
{
    const PS4_DXGI_FORMAT_INFO *Info = Ps4DxgiFormatInfo(Format);
    BOOL Signed;

    return (Info->Flags & PS4_DXGI_SAMPLE) != 0U && Format != (DXGI_FORMAT)Info->Typeless &&
           Ps4IntegerFormatBits(Format, &Signed) == 0U && Format != DXGI_FORMAT_X24_TYPELESS_G8_UINT &&
           Format != DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
}

static VOID APIENTRY
Ps4CheckFormatSupport(
    D3D10DDI_HDEVICE hDevice,
    DXGI_FORMAT Format,
    UINT *pFormatCaps)
{
    const PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    const PS4_DXGI_FORMAT_INFO *Info;
    UINT Caps = 0;

    if (pFormatCaps == NULL)
        return;

    Info = Ps4DxgiFormatInfo(Format);
    if (Format == DXGI_FORMAT_NV12 && Dev && Dev->HasUvdDecode)
        Caps = D3D11_1DDI_FORMAT_SUPPORT_DECODER_OUTPUT;
    /* Level 10_0 makes XR_BIAS optional, and nothing here scans it out. Higher levels report it anyway. */
    else if (!Info->Known || Format == DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM ||
             (Ps4DxgiIsPacked422(Format) && (!Dev || !Dev->HasTextureFormats)))
        Caps = D3D10_DDI_FORMAT_SUPPORT_NOT_SUPPORTED;
    /* The runtime takes the depth-stencil use of a format without DDI bits from the format. */
    if ((Info->Flags & PS4_DXGI_SAMPLE) || ((Info->Flags & PS4_DXGI_EXTRA) && Dev && Dev->HasTextureFormats))
        Caps |= D3D10_DDI_FORMAT_SUPPORT_SHADER_SAMPLE;
    if (Info->Flags & PS4_DXGI_RENDER)
        Caps |= D3D10_DDI_FORMAT_SUPPORT_RENDERTARGET;
    if (Info->Flags & PS4_DXGI_BLEND)
        Caps |= D3D10_DDI_FORMAT_SUPPORT_BLENDABLE;
    if (Info->Flags & PS4_DXGI_VERTEX)
        Caps |= D3D11_1DDI_FORMAT_SUPPORT_VERTEX_BUFFER;
    if (Info->Flags & PS4_DXGI_BUFFER)
        Caps |= D3D11_1DDI_FORMAT_SUPPORT_BUFFER;
    if (Info->Flags & PS4_DXGI_UAV)
        Caps |= D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES | D3DWDDM2_0DDI_FORMAT_SUPPORT_UAV_READS;
    if (Ps4DxgiFormatHasGather(Format) || (Ps4DxgiIsPacked422(Format) && Dev && Dev->HasTextureFormats))
        Caps |= D3D11_1DDI_FORMAT_SUPPORT_SHADER_GATHER;

    if (Dev && Ps4MsaaColorFormatSupported(Dev, Format))
        Caps |= D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
    if (Dev && ((Dev->HasExperimentalMsaaDepthSrv && Format == DXGI_FORMAT_R32_FLOAT) ||
                (Dev->HasExperimentalMsaaD16Srv && Format == DXGI_FORMAT_R16_UNORM) ||
                (Dev->HasExperimentalMsaaD32S8Srvs &&
                 (Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS || Format == DXGI_FORMAT_X32_TYPELESS_G8X24_UINT ||
                  (Dev->HasExperimentalMsaaD24S8 &&
                   (Format == DXGI_FORMAT_R24_UNORM_X8_TYPELESS || Format == DXGI_FORMAT_X24_TYPELESS_G8_UINT))))))
        Caps |= D3D10_DDI_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
    *pFormatCaps = Caps;
}

static VOID APIENTRY
Ps4CheckMultisampleQualityLevels(
    D3D10DDI_HDEVICE hDevice,
    DXGI_FORMAT Format,
    UINT SampleCount,
    UINT *pNumQualityLevels)
{
    const PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    UINT Support = 0;

    if (pNumQualityLevels == NULL)
        return;

    if (SampleCount != 1U)
    {
        *pNumQualityLevels = Dev && (SampleCount == 4U || SampleCount == 8U) &&
            (SampleCount == 4U || Ps4DxgiFormatBpp(Format) < 16U) &&
            (Ps4MsaaColorFormatSupported(Dev, Format) || Ps4MsaaTypelessColorSupported(Dev, Format) ||
             Ps4ExperimentalMsaaDepthResourceFormat(Dev, Format) != PS4_3D_FMT_UNKNOWN ||
             (Dev->HasExperimentalMsaaD32S8Srvs &&
              (Ps4MsaaDepthViewFormat(PS4_3D_FMT_D32_FLOAT_S8X24_UINT, Format) != PS4_3D_FMT_UNKNOWN ||
               (Dev->HasExperimentalMsaaD24S8 &&
                Ps4MsaaDepthViewFormat(PS4_3D_FMT_D24_UNORM_S8_UINT, Format) != PS4_3D_FMT_UNKNOWN))) ||
             Ps4ExperimentalMsaaDepthFormat(Dev, Format)) ? 1U : 0U;
        return;
    }

    Ps4CheckFormatSupport(hDevice, Format, &Support);
    *pNumQualityLevels = (Support == D3D10_DDI_FORMAT_SUPPORT_NOT_SUPPORTED) ? 0U : 1U;
}

static VOID APIENTRY
Ps4CheckCounterInfo(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_COUNTER_INFO *pCounterInfo)
{
    (VOID)hDevice;
    if (pCounterInfo != NULL)
        ZeroMemory(pCounterInfo, sizeof(*pCounterInfo));
}

static VOID APIENTRY
Ps4CheckCounter(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_QUERY Query,
    D3D10DDI_COUNTER_TYPE *pCounterType,
    UINT *pActiveCounters,
    LPSTR pName,
    UINT *pNameLength,
    LPSTR pUnits,
    UINT *pUnitsLength,
    LPSTR pDescription,
    UINT *pDescriptionLength)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    (VOID)Query;
    (VOID)pCounterType;
    (VOID)pActiveCounters;
    (VOID)pName;
    (VOID)pNameLength;
    (VOID)pUnits;
    (VOID)pUnitsLength;
    (VOID)pDescription;
    (VOID)pDescriptionLength;
    Ps4SetError(Dev, E_INVALIDARG);
}

/* ============================================================================
 * Unused Stage / Deferred Context / Misc Safe Stubs
 * ============================================================================ */

static VOID APIENTRY
Ps4SoSetTargets(D3D10DDI_HDEVICE hDevice, UINT Count, UINT ClearCount,
                const D3D10DDI_HRESOURCE *Buffers, const UINT *Offsets)
{
    PS4_D3D11_DEVICE *Dev = hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Targets[PS4_GCN_SO_SLOTS] = {0};
    UINT TargetOffsets[PS4_GCN_SO_SLOTS] = {0};
    PS4_GCN_SO_TARGET Plan;
    UINT i;

    if (!Dev)
        return;
    if (!Dev->HasPrivateSo)
    {
        if (Count || ClearCount)
            Ps4SetError(Dev, E_NOTIMPL);
        return;
    }
    if (Count > PS4_GCN_SO_SLOTS || ClearCount > PS4_GCN_SO_SLOTS - Count || (Count && (!Buffers || !Offsets)))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Count && !ClearCount)
        return;
    memcpy(Targets, Dev->SoTargets, sizeof(Targets));
    memcpy(TargetOffsets, Dev->SoOffsetBytes, sizeof(TargetOffsets));
    for (i = 0; i < Count + ClearCount; ++i)
    {
        PS4_D3D11_RESOURCE *Target;
        UINT Offset;
        if (i >= Count)
        {
            Targets[i] = NULL;
            TargetOffsets[i] = 0;
            continue;
        }
        Target = Buffers[i].pDrvPrivate;
        Offset = Offsets[i];
        if (!Target)
        {
            Targets[i] = NULL;
            TargetOffsets[i] = 0;
            continue;
        }
        if (i && !Dev->HasPrivateSoSlots)
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        if (Target->Dimension != D3D10DDIRESOURCE_BUFFER ||
            Target->Usage != D3D10_DDI_USAGE_DEFAULT ||
            !(Target->BindFlags & D3D10_DDI_BIND_STREAM_OUTPUT) || !Target->hAllocation ||
            Target->DynamicRingEnabled || Target->IsShared || Target->IsOpened ||
            (Target->ByteSize & 3U))
        {
            Ps4SetError(Dev, E_NOTIMPL);
            return;
        }
        if (Ps4GcnPlanSoTarget(Target->ByteSize, Offset, &Plan) || Plan.Mode == PS4_GCN_SO_UNBOUND)
        {
            Ps4SetError(Dev, E_INVALIDARG);
            return;
        }
        if (Plan.Mode == PS4_GCN_SO_APPEND && !Target->SoStrideBytes)
            Offset = 0; /* First use has no GPU cursor to restore. */
        Targets[i] = Target;
        TargetOffsets[i] = Offset;
    }
    memcpy(Dev->SoTargets, Targets, sizeof(Targets));
    memcpy(Dev->SoOffsetBytes, TargetOffsets, sizeof(TargetOffsets));
}
/*
 * The runtime reports that a later command reads what an earlier one wrote. The miniport runs
 * the commands in order, flushes the caches after each of them and waits between engines, both
 * within one submission and across two, so submitting here would only cost time. Functions that
 * read with the CPU submit the commands themselves.
 */
static VOID
Ps4NoteReadAfterWrite(PS4_D3D11_DEVICE *Dev, const PS4_D3D11_RESOURCE *Res)
{
    if (Dev != NULL && Res != NULL)
        Ps4UmdStatsAdd(PS4_UMD_STAT_HAZARDS,
                       Dev->CommandOffset > 0 && Res->LastQueuedBatch == Dev->CurrentBatch);
}

static VOID APIENTRY
Ps4ResourceReadAfterWriteHazard(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hResource)
{
    Ps4NoteReadAfterWrite((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                          (const PS4_D3D11_RESOURCE *)hResource.pDrvPrivate);
}

static VOID APIENTRY
Ps4ShaderResourceViewReadAfterWriteHazard(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADERRESOURCEVIEW hView,
    D3D10DDI_HRESOURCE hResource)
{
    const PS4_D3D11_SRV *View = (const PS4_D3D11_SRV *)hView.pDrvPrivate;

    Ps4NoteReadAfterWrite((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                          View != NULL ? View->Resource
                                       : (const PS4_D3D11_RESOURCE *)hResource.pDrvPrivate);
}
static VOID APIENTRY Ps4NoopSetTextFilterSize(D3D10DDI_HDEVICE d, UINT w, UINT h) { (VOID)d; (VOID)w; (VOID)h; }
static VOID APIENTRY
Ps4SetResourceMinLod(D3D10DDI_HDEVICE hDevice, D3D10DDI_HRESOURCE hResource, FLOAT MinLod)
{
    PS4_D3D11_RESOURCE *Res = (PS4_D3D11_RESOURCE *)hResource.pDrvPrivate;

    (VOID)hDevice;
    if (Res != NULL && (Res->MiscFlags & D3D11_DDI_RESOURCE_MISC_RESOURCE_CLAMP) != 0U)
        Res->ResourceMinLod = MinLod;
}
static VOID APIENTRY
Ps4CopyStructureCount(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE hDstBuffer,
    UINT Offset,
    D3D11DDI_HUNORDEREDACCESSVIEW hSrcView)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Dst = (PS4_D3D11_RESOURCE *)hDstBuffer.pDrvPrivate;
    PS4_D3D11_UAV *Uav = (PS4_D3D11_UAV *)hSrcView.pDrvPrivate;

    if (Dev == NULL || Dst == NULL || Uav == NULL ||
        Uav->hCounterAllocation == 0 || Dst->hAllocation == 0 ||
        (Dst->Dimension != D3D10DDIRESOURCE_BUFFER && Dst->Dimension != D3D11DDIRESOURCE_BUFFEREX) ||
        Dst->SubresourceCount == 0 || (Offset & 3U) != 0 ||
        Offset > Dst->ByteSize || Dst->ByteSize - Offset < PS4_3D_CS_COUNTER_BYTES)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    if (!Ps4PredicateAllows(Dev, Dev->HasGpuPredicatedCopy))
        return;

    if (!Ps4QueueLinearCopy(Dev, Uav->hCounterAllocation, 0,
                            Dst->hAllocation, Dst->Subresources[0].Offset + Offset, PS4_3D_CS_COUNTER_BYTES))
    {
        Ps4SetError(Dev, E_FAIL);
        return;
    }
    Uav->CounterLastQueuedBatch = Dev->CurrentBatch;
    Ps4MarkResourceQueued(Dev, Dst);
}

static VOID APIENTRY Ps4RelocateDeviceFuncs(D3D10DDI_HDEVICE d, D3D11DDI_DEVICEFUNCS *f) { (VOID)d; (VOID)f; }
static VOID APIENTRY Ps4CheckDeferredContextHandleSizes(D3D10DDI_HDEVICE d, UINT *n, D3D11DDI_HANDLESIZE *s) { (VOID)d; (VOID)s; if (n) *n = 0; }
static SIZE_T APIENTRY Ps4CalcDeferredContextHandleSize(D3D10DDI_HDEVICE d, D3D11DDI_HANDLETYPE t, VOID *o) { (VOID)d; (VOID)t; (VOID)o; return 0; }
static SIZE_T APIENTRY Ps4CalcPrivateDeferredContextSize(D3D10DDI_HDEVICE d, const D3D11DDIARG_CALCPRIVATEDEFERREDCONTEXTSIZE *a) { (VOID)d; (VOID)a; return sizeof(PS4_D3D11_COMMAND_LIST); }
static VOID APIENTRY Ps4CreateDeferredContext(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEDEFERREDCONTEXT *a) { (VOID)a; Ps4SetError((PS4_D3D11_DEVICE *)d.pDrvPrivate, E_NOTIMPL); }
static HRESULT APIENTRY Ps4RecycleCreateDeferredContext(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATEDEFERREDCONTEXT *a) { (VOID)d; (VOID)a; return E_NOTIMPL; }
static VOID APIENTRY Ps4AbandonCommandList(D3D10DDI_HDEVICE d) { (VOID)d; }
static SIZE_T APIENTRY Ps4CalcPrivateCommandListSize(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *a) { (VOID)d; (VOID)a; return sizeof(PS4_D3D11_COMMAND_LIST); }
static VOID APIENTRY Ps4CreateCommandList(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *a, D3D11DDI_HCOMMANDLIST c, D3D11DDI_HRTCOMMANDLIST r) { (VOID)d; (VOID)a; (VOID)c; (VOID)r; }
static VOID APIENTRY Ps4DestroyCommandList(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST c) { (VOID)d; (VOID)c; }
static VOID APIENTRY Ps4RecycleCommandList(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST c) { (VOID)d; (VOID)c; }
static HRESULT APIENTRY Ps4RecycleCreateCommandList(D3D10DDI_HDEVICE d, const D3D11DDIARG_CREATECOMMANDLIST *a, D3D11DDI_HCOMMANDLIST c, D3D11DDI_HRTCOMMANDLIST r) { (VOID)d; (VOID)a; (VOID)c; (VOID)r; return S_OK; }
static VOID APIENTRY Ps4CommandListExecute(D3D10DDI_HDEVICE d, D3D11DDI_HCOMMANDLIST c) { (VOID)d; (VOID)c; }

/* ============================================================================
 * DXGI 1.1 Base DDI Functions
 * ============================================================================ */

/* Room for the fields of Ps4DescribeKernelTimes with ten digits each. */
#define PS4_KERNEL_TIMES_TEXT 512U

/* The change of every counter since the last call. FALSE for the first call. */
static BOOL
Ps4KernelCounterDeltas(
    volatile LONG *Started,
    volatile LONG *Last,
    const ULONGLONG *Now,
    ULONG *Delta,
    UINT Count)
{
    UINT i;

    /* The low halves are enough for a difference. */
    for (i = 0; i < Count; ++i)
        Delta[i] = (ULONG)Now[i] - (ULONG)InterlockedExchange(&Last[i], (LONG)(ULONG)Now[i]);
    return InterlockedExchange(Started, 1) != 0;
}

/*
 * Write what the kernel driver counted since the last call as fields of the statistics
 * line. The first call only takes the starting point, and starts the kernel counters.
 * An older kernel driver knows only the first query, or none: its fields are missing.
 */
static VOID
Ps4DescribeKernelTimes(
    PS4_D3D11_DEVICE *Dev,
    CHAR *Text,
    UINT TextSize)
{
    static volatile LONG LastTimes[8], LastCounts[12], TimesStarted, CountsStarted;
    PS4GPU_ESCAPE_QUERY_WDDM_TIMES Times;
    PS4GPU_ESCAPE_QUERY_WDDM_COUNTS Counts;
    ULONG Delta[ARRAYSIZE(LastCounts)];
    UINT Length = 0;

    Text[0] = 0;
    if (Dev->KTCallbacks.pfnEscapeCb == NULL)
        return;

    if (Ps4QueryKernelCounters(Dev, PS4GPU_ESCAPE_OP_QUERY_WDDM_TIMES, &Times.Header, sizeof(Times)))
    {
        const ULONGLONG Now[ARRAYSIZE(LastTimes)] =
        {
            Times.GpuBusyUs, Times.GpuUnsureUs, Times.GpuStarts, Times.RenderUs,
            Times.EmitUs, Times.Submits, Times.QueuedAhead, Times.Stalls
        };

        if (Ps4KernelCounterDeltas(&TimesStarted, LastTimes, Now, Delta, ARRAYSIZE(Now)))
        {
            _snprintf(Text, TextSize - 1U,
                      " gpu_us=%lu gpu_unsure_us=%lu gpu_starts=%lu kmd_render_us=%lu kmd_emit_us=%lu "
                      "kmd_submits=%lu kmd_queued=%lu kmd_stalls=%lu",
                      Delta[0], Delta[1], Delta[2], Delta[3], Delta[4], Delta[5], Delta[6], Delta[7]);
            Text[TextSize - 1U] = 0;
            Length = (UINT)strlen(Text);
        }
    }

    if (Ps4QueryKernelCounters(Dev, PS4GPU_ESCAPE_OP_QUERY_WDDM_COUNTS, &Counts.Header, sizeof(Counts)))
    {
        const ULONGLONG Now[ARRAYSIZE(LastCounts)] =
        {
            Counts.StallsEngine, Counts.StallsSlots, Counts.StallsRing, Counts.StallsStream,
            Counts.StallsOther, Counts.GfxIbs, Counts.GfxFences, Counts.SdmaFences,
            Counts.EngineChanges, Counts.EngineWaits, Counts.PresentCopies, Counts.PresentWaitUs
        };

        if (Ps4KernelCounterDeltas(&CountsStarted, LastCounts, Now, Delta, ARRAYSIZE(Now)))
        {
            _snprintf(Text + Length, TextSize - Length - 1U,
                      " (engine=%lu slots=%lu ring=%lu stream=%lu other=%lu) gfx_ibs=%lu gfx_fences=%lu "
                      "sdma_fences=%lu engine_changes=%lu engine_waits=%lu frame_copies=%lu frame_copy_us=%lu",
                      Delta[0], Delta[1], Delta[2], Delta[3], Delta[4], Delta[5], Delta[6], Delta[7],
                      Delta[8], Delta[9], Delta[10], Delta[11]);
            Text[TextSize - 1U] = 0;
        }
    }
}

static HRESULT APIENTRY
Ps4DxgiPresent(DXGI_DDI_ARG_PRESENT *pPresentData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *Src;
    PS4_D3D11_RESOURCE *Dst;
    DXGIDDICB_PRESENT PresentCb;
    LONGLONG Started;
    HRESULT Hr;

    if (pPresentData == NULL)
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pPresentData->hDevice;
    Src = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pPresentData->hSurfaceToPresent;
    Dst = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pPresentData->hDstResource;
    if (Dev == NULL || Src == NULL || Src->hAllocation == 0 ||
        Dev->DXGICallbacks == NULL ||
        Dev->DXGICallbacks->pfnPresentCb == NULL)
    {
        return E_INVALIDARG;
    }

    /* Do not flip the compositor primary when its draws were not submitted. */
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_PRESENT, Dev->CommandOffset != 0);
    Hr = Ps4FlushCommandBuffer(Dev);
    if (FAILED(Hr))
        return Hr;
    if (Ps4UmdStatsDue())
    {
        CHAR Kernel[PS4_KERNEL_TIMES_TEXT];

        Ps4DescribeKernelTimes(Dev, Kernel, sizeof(Kernel));
        Ps4UmdStatsWrite("d3d11", Kernel);
    }

    ZeroMemory(&PresentCb, sizeof(PresentCb));
    PresentCb.hSrcAllocation = Src->hAllocation;
    PresentCb.hDstAllocation = (Dst != NULL) ? Dst->hAllocation : 0;
    PresentCb.pDXGIContext = pPresentData->pDXGIContext;
    PresentCb.hContext = Dev->hContext;
    PresentCb.BroadcastContextCount = 0;

    Started = Ps4UmdStatsLockBegin();
    Hr = Dev->DXGICallbacks->pfnPresentCb(
        Dev->hRTDevice.handle, &PresentCb);
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_PRESENT_MICROSECONDS, Started);
    return Hr;
}

static HRESULT APIENTRY
Ps4DxgiGetGammaCaps(DXGI_DDI_ARG_GET_GAMMA_CONTROL_CAPS *pGammaData)
{
    if (pGammaData == NULL || pGammaData->pGammaCapabilities == NULL)
        return E_INVALIDARG;

    ZeroMemory(pGammaData->pGammaCapabilities, sizeof(*pGammaData->pGammaCapabilities));
    pGammaData->pGammaCapabilities->ScaleAndOffsetSupported = FALSE;
    pGammaData->pGammaCapabilities->MaxConvertedValue = 1.0f;
    pGammaData->pGammaCapabilities->MinConvertedValue = 0.0f;
    pGammaData->pGammaCapabilities->NumGammaControlPoints = 0;
    return S_OK;
}

static HRESULT APIENTRY
Ps4DxgiSetDisplayMode(DXGI_DDI_ARG_SETDISPLAYMODE *pDisplayModeData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *Res;
    D3DDDICB_SETDISPLAYMODE Cb;

    if (pDisplayModeData == NULL)
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pDisplayModeData->hDevice;
    Res = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pDisplayModeData->hResource;
    if (Dev == NULL || Res == NULL || Res->hAllocation == 0)
        return E_INVALIDARG;

    if (Dev->KTCallbacks.pfnSetDisplayModeCb == NULL)
        return S_OK;

    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DXGI, Dev->CommandOffset != 0);
    (VOID)Ps4FlushCommandBuffer(Dev);

    ZeroMemory(&Cb, sizeof(Cb));
    Cb.hPrimaryAllocation = Res->hAllocation;
    return Dev->KTCallbacks.pfnSetDisplayModeCb(Dev->hRTDevice.handle, &Cb);
}

static HRESULT APIENTRY
Ps4DxgiSetResourcePriority(DXGI_DDI_ARG_SETRESOURCEPRIORITY *pPriorityData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *Res;
    D3DDDICB_SETPRIORITY Cb;
    UINT Priority;

    if (pPriorityData == NULL)
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pPriorityData->hDevice;
    Res = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pPriorityData->hResource;
    if (Dev == NULL || Res == NULL)
        return E_INVALIDARG;

    if (Dev->KTCallbacks.pfnSetPriorityCb == NULL || Res->hRTResource.handle == NULL)
        return S_OK;

    Priority = pPriorityData->Priority;
    ZeroMemory(&Cb, sizeof(Cb));
    Cb.hResource = Res->hRTResource.handle;
    Cb.pPriorities = &Priority;
    return Dev->KTCallbacks.pfnSetPriorityCb(Dev->hRTDevice.handle, &Cb);
}

static HRESULT APIENTRY
Ps4DxgiQueryResourceResidency(DXGI_DDI_ARG_QUERYRESOURCERESIDENCY *pResidencyData)
{
    PS4_D3D11_DEVICE *Dev;
    SIZE_T i;

    if (pResidencyData == NULL || pResidencyData->pStatus == NULL ||
        (pResidencyData->Resources > 0 && pResidencyData->pResources == NULL))
    {
        return E_INVALIDARG;
    }

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pResidencyData->hDevice;
    for (i = 0; i < pResidencyData->Resources; ++i)
    {
        PS4_D3D11_RESOURCE *Res =
            (PS4_D3D11_RESOURCE *)(ULONG_PTR)pResidencyData->pResources[i];
        D3DDDI_RESIDENCYSTATUS Status = D3DDDI_RESIDENCYSTATUS_RESIDENTINGPUMEMORY;

        if (Dev != NULL && Res != NULL && Res->hRTResource.handle != NULL &&
            Dev->KTCallbacks.pfnQueryResidencyCb != NULL)
        {
            D3DDDICB_QUERYRESIDENCY Cb;
            ZeroMemory(&Cb, sizeof(Cb));
            Cb.hResource = Res->hRTResource.handle;
            Cb.pResidencyStatus = &Status;
            if (FAILED(Dev->KTCallbacks.pfnQueryResidencyCb(Dev->hRTDevice.handle, &Cb)))
                Status = D3DDDI_RESIDENCYSTATUS_RESIDENTINGPUMEMORY;
        }

        switch (Status)
        {
            case D3DDDI_RESIDENCYSTATUS_RESIDENTINSHAREDMEMORY:
                pResidencyData->pStatus[i] = DXGI_DDI_RESIDENCY_RESIDENT_IN_SHARED_MEMORY;
                break;
            case D3DDDI_RESIDENCYSTATUS_NOTRESIDENT:
                pResidencyData->pStatus[i] = DXGI_DDI_RESIDENCY_EVICTED_TO_DISK;
                break;
            case D3DDDI_RESIDENCYSTATUS_RESIDENTINGPUMEMORY:
            default:
                pResidencyData->pStatus[i] = DXGI_DDI_RESIDENCY_FULLY_RESIDENT;
                break;
        }
    }

    return S_OK;
}

typedef struct _PS4_ROTATABLE_BACKING
{
    D3DKMT_HANDLE hKMResource;
    D3DKMT_HANDLE hAllocation;
    UINT ByteSize;
    UINT TotalAllocBytes;
    BOOL IsPrimary;
    BOOL IsShared;
    BOOL IsOpened;
    BOOL HasSoftGpuPrivate;
    BOOL PitchAlignedForRtv;
    PS4_D3D11_SUBRESOURCE InlineSubresource;
    PS4_D3D11_SUBRESOURCE *Subresources;
    UINT SubresourceCount;
    UINT64 LastQueuedBatch;
    BOOL IsMapped;
    UINT MapRefCount;
    UINT MappedSubresource;
    D3DKMT_HANDLE MappedAllocation;
    VOID *MappedPtr;
} PS4_ROTATABLE_BACKING;

static VOID
Ps4CaptureBacking(const PS4_D3D11_RESOURCE *Res, PS4_ROTATABLE_BACKING *Out)
{
    Out->hKMResource = Res->hKMResource;
    Out->hAllocation = Res->hAllocation;
    Out->ByteSize = Res->ByteSize;
    Out->TotalAllocBytes = Res->TotalAllocBytes;
    Out->IsPrimary = Res->IsPrimary;
    Out->IsShared = Res->IsShared;
    Out->IsOpened = Res->IsOpened;
    Out->HasSoftGpuPrivate = Res->HasSoftGpuPrivate;
    Out->PitchAlignedForRtv = Res->PitchAlignedForRtv;
    Out->InlineSubresource = Res->InlineSubresource;
    Out->Subresources = (Res->Subresources == &Res->InlineSubresource) ? NULL : Res->Subresources;
    Out->SubresourceCount = Res->SubresourceCount;
    Out->LastQueuedBatch = Res->LastQueuedBatch;
    Out->IsMapped = Res->IsMapped;
    Out->MapRefCount = Res->MapRefCount;
    Out->MappedSubresource = Res->MappedSubresource;
    Out->MappedAllocation = Res->MappedAllocation;
    Out->MappedPtr = Res->MappedPtr;
}

static VOID
Ps4ApplyBacking(PS4_D3D11_RESOURCE *Res, const PS4_ROTATABLE_BACKING *In)
{
    Res->hKMResource = In->hKMResource;
    Res->hAllocation = In->hAllocation;
    Res->ByteSize = In->ByteSize;
    Res->TotalAllocBytes = In->TotalAllocBytes;
    Res->IsPrimary = In->IsPrimary;
    Res->IsShared = In->IsShared;
    Res->IsOpened = In->IsOpened;
    Res->HasSoftGpuPrivate = In->HasSoftGpuPrivate;
    Res->PitchAlignedForRtv = In->PitchAlignedForRtv;
    Res->InlineSubresource = In->InlineSubresource;
    Res->Subresources = (In->Subresources != NULL) ? In->Subresources : &Res->InlineSubresource;
    Res->SubresourceCount = In->SubresourceCount;
    Res->LastQueuedBatch = In->LastQueuedBatch;
    Res->IsMapped = In->IsMapped;
    Res->MapRefCount = In->MapRefCount;
    Res->MappedSubresource = In->MappedSubresource;
    Res->MappedAllocation = In->MappedAllocation;
    Res->MappedPtr = In->MappedPtr;
}

static HRESULT APIENTRY
Ps4DxgiRotateResourceIdentities(DXGI_DDI_ARG_ROTATE_RESOURCE_IDENTITIES *pRotateData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *FirstRes;
    PS4_ROTATABLE_BACKING FirstBacking;
    UINT i;

    if (pRotateData == NULL || (pRotateData->Resources > 0 && pRotateData->pResources == NULL))
        return E_INVALIDARG;
    if (pRotateData->Resources < 2U)
        return S_OK;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pRotateData->hDevice;
    if (Dev != NULL && Dev->CommandOffset > 0)
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DXGI, 1);
        (VOID)Ps4FlushCommandBuffer(Dev);
    }

    for (i = 0; i < pRotateData->Resources; ++i)
    {
        if (pRotateData->pResources[i] == 0)
            return E_INVALIDARG;
    }

    /*
     * Left-rotate backing identities: res[i] <- old res[(i + 1) % N], matching
     * The runtime rotate-identity callback keeps hRTResource bound
     * to each wrapper while its underlying WDDM allocation rotates.
     */
    FirstRes = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pRotateData->pResources[0];
    Ps4CaptureBacking(FirstRes, &FirstBacking);
    for (i = 0; i + 1U < pRotateData->Resources; ++i)
    {
        PS4_D3D11_RESOURCE *Dst = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pRotateData->pResources[i];
        PS4_D3D11_RESOURCE *Src = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pRotateData->pResources[i + 1U];
        PS4_ROTATABLE_BACKING Tmp;
        Ps4CaptureBacking(Src, &Tmp);
        Ps4ApplyBacking(Dst, &Tmp);
    }
    Ps4ApplyBacking((PS4_D3D11_RESOURCE *)(ULONG_PTR)pRotateData->pResources[pRotateData->Resources - 1U],
                    &FirstBacking);
    return S_OK;
}

static HRESULT APIENTRY
Ps4DxgiBlt(DXGI_DDI_ARG_BLT *pBltData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *Dst;
    PS4_D3D11_RESOURCE *Src;
    const PS4_D3D11_SUBRESOURCE *DstSub;
    const PS4_D3D11_SUBRESOURCE *SrcSub;
    PS4_WDDM_3D_CMD *Cmd;
    UINT CmdOff;
    LONG DstLeft, DstTop, DstRight, DstBottom;
    UINT CopyW, CopyH;
    BOOL SameFormat;
    BOOL SameSize;
    BOOL IdentityRotate;
    BOOL DstInBounds;
    BOOL DstPitchAligned;
    BOOL UseCopy2d;

    if (pBltData == NULL)
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pBltData->hDevice;
    Dst = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pBltData->hDstResource;
    Src = (PS4_D3D11_RESOURCE *)(ULONG_PTR)pBltData->hSrcResource;
    if (Dev == NULL || Dst == NULL || Src == NULL ||
        Dst->hAllocation == 0 || Src->hAllocation == 0 ||
        pBltData->DstSubresource >= Dst->SubresourceCount ||
        pBltData->SrcSubresource >= Src->SubresourceCount)
    {
        return E_INVALIDARG;
    }

    DstSub = &Dst->Subresources[pBltData->DstSubresource];
    SrcSub = &Src->Subresources[pBltData->SrcSubresource];

    DstLeft = (LONG)pBltData->DstLeft;
    DstTop = (LONG)pBltData->DstTop;
    DstRight = (LONG)pBltData->DstRight;
    DstBottom = (LONG)pBltData->DstBottom;
    if (DstRight <= DstLeft || DstBottom <= DstTop)
    {
        DstLeft = 0;
        DstTop = 0;
        DstRight = (LONG)DstSub->Width;
        DstBottom = (LONG)DstSub->Height;
    }

    CopyW = (UINT)(DstRight - DstLeft);
    CopyH = (UINT)(DstBottom - DstTop);
    SameFormat = (Src->Ps4Format == Dst->Ps4Format &&
                  Src->BytesPerPixel == Dst->BytesPerPixel) ||
                 (Src->Ps4Format == PS4_3D_FMT_B8G8R8A8_UNORM &&
                  Dst->Ps4Format == PS4_3D_FMT_B8G8R8X8_UNORM &&
                  Src->BytesPerPixel == 4U && Dst->BytesPerPixel == 4U);
    SameSize = (SrcSub->Width == CopyW && SrcSub->Height == CopyH);
    IdentityRotate = (pBltData->Rotate == DXGI_DDI_MODE_ROTATION_UNSPECIFIED ||
                      pBltData->Rotate == DXGI_DDI_MODE_ROTATION_IDENTITY);
    DstInBounds = (DstLeft >= 0 && DstTop >= 0 &&
                   DstRight <= (LONG)DstSub->Width &&
                   DstBottom <= (LONG)DstSub->Height);
    DstPitchAligned = Ps4IsPitchAlignedForCb(DstSub->RowPitch, Dst->BytesPerPixel);

    /*
     * Route 1:1 identical-format Blts (including unaligned-pitch GDI surfaces)
     * through sDMA0 COPY_2D, which supports arbitrary row pitches without the
     * GFX7 CB 8-pixel pitch alignment restriction.
     */
    UseCopy2d = (SameFormat && SameSize && IdentityRotate && DstInBounds);
    if (!UseCopy2d && !DstPitchAligned)
        return E_INVALIDARG;

    UINT CopiedRows = 0U;
    do
    {
        UINT Rows = UseCopy2d ? min(128U, CopyH - CopiedRows) : CopyH;
        if (!Ps4EnsureCommandSpace(Dev, sizeof(PS4_WDDM_3D_CMD), 2, 2))
            return E_OUTOFMEMORY;

        CmdOff = Dev->CommandOffset;
        Cmd = (PS4_WDDM_3D_CMD *)(Dev->pCommandBuffer + CmdOff);
        Ps4InitCmdHeader(Cmd, UseCopy2d ? PS4_3D_OP_COPY_2D : PS4_3D_OP_BLT_CONVERT);

        Cmd->CopyFormat = (ULONG)Src->Ps4Format;
        Cmd->RtvFormat = (ULONG)Dst->Ps4Format;
        Cmd->SrcPitchBytes = SrcSub->RowPitch;
        Cmd->DstPitchBytes = DstSub->RowPitch;
        Cmd->SrcWidth = SrcSub->Width;
        Cmd->SrcHeight = SrcSub->Height;
        Cmd->DstWidth = DstSub->Width;
        Cmd->DstHeight = DstSub->Height;
        Cmd->SrcX = 0;
        Cmd->SrcY = (LONG)CopiedRows;
        Cmd->SrcRight = (LONG)SrcSub->Width;
        Cmd->SrcBottom = Cmd->SrcY + (LONG)Rows;
        Cmd->DstX = DstLeft;
        Cmd->DstY = DstTop + (LONG)CopiedRows;
        Cmd->DstRight = DstRight;
        Cmd->DstBottom = Cmd->DstY + (LONG)Rows;
        Cmd->CopyWidth = CopyW;
        Cmd->CopyHeight = Rows;
        Cmd->CopyBpp = Dst->BytesPerPixel;
        Cmd->BltLinearFilter = (!UseCopy2d &&
                                (pBltData->Flags.Stretch || !SameSize)) ? 1U : 0U;
        if (UseCopy2d && Rows != CopyH)
        {
            Cmd->DrawFlags |= PS4_3D_DRAW_SCISSOR_ENABLE;
            Cmd->ScissorLeft = DstLeft;
            Cmd->ScissorTop = Cmd->DstY;
            Cmd->ScissorRight = DstRight;
            Cmd->ScissorBottom = Cmd->DstBottom;
        }

        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress),
                        Src->hAllocation, SrcSub->Offset, FALSE);
        Ps4AddPatchAddr(Dev, CmdOff, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress),
                        Dst->hAllocation, DstSub->Offset, TRUE);
        Dev->CommandOffset += sizeof(PS4_WDDM_3D_CMD);
        CopiedRows += Rows;
    } while (CopiedRows < CopyH);

    Ps4MarkResourceQueued(Dev, Src);
    Ps4MarkResourceQueued(Dev, Dst);

    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DXGI, Dev->CommandOffset != 0);
    return Ps4FlushCommandBuffer(Dev);
}

static HRESULT APIENTRY
Ps4DxgiResolveSharedResource(DXGI_DDI_ARG_RESOLVESHAREDRESOURCE *pResolveData)
{
    PS4_D3D11_DEVICE *Dev;
    PS4_D3D11_RESOURCE *Resource;

    if (pResolveData == NULL)
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)(ULONG_PTR)pResolveData->hDevice;
    Resource =
        (PS4_D3D11_RESOURCE *)(ULONG_PTR)pResolveData->hResource;
    if (Dev == NULL || Resource == NULL)
        return E_INVALIDARG;
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DXGI, Dev->CommandOffset != 0);
    return Dev->CommandOffset != 0 ? Ps4FlushCommandBuffer(Dev) : S_OK;
}

/* ============================================================================
 * WDDM 2.x D3D11 video DDI
 * ============================================================================ */

static const GUID Ps4H264Profile =
{
    0x1b81be68, 0xa0c7, 0x11d3,
    {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}
};
static const GUID Ps4NoEncryption =
{
    0x1b81bed0, 0xa0c7, 0x11d3,
    {0xb9, 0x84, 0, 0xc0, 0x4f, 0x2e, 0x73, 0xc5}
};

typedef struct _PS4_D3D11_VIDEO_BUFFER
{
    D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE Type;
    D3DDDIFORMAT Format;
    UINT Size;
} PS4_D3D11_VIDEO_BUFFER;

static const PS4_D3D11_VIDEO_BUFFER Ps4VideoBuffers[] =
{
    {D3D11_1DDI_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS,
     D3DDDIFMT_PICTUREPARAMSDATA, sizeof(DXVA_PicParams_H264)},
    {D3D11_1DDI_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX,
     D3DDDIFMT_INVERSEQUANTIZATIONDATA, sizeof(DXVA_Qmatrix_H264)},
    {D3D11_1DDI_VIDEO_DECODER_BUFFER_SLICE_CONTROL,
     D3DDDIFMT_SLICECONTROLDATA,
     PS4_UVD_H264_MAX_SLICES * sizeof(DXVA_Slice_H264_Short)},
    {D3D11_1DDI_VIDEO_DECODER_BUFFER_BITSTREAM,
     D3DDDIFMT_BITSTREAMDATA,
     PS4_UVD_H264_MAX_TRANSFER_BYTES + PS4_UVD_H264_SEQUENCE_BYTES},
};

static BOOL
Ps4VideoProfileSupported(_In_ const GUID *Profile)
{
    return Profile != NULL && IsEqualGUID(Profile, &Ps4H264Profile);
}

static BOOL
Ps4VideoDescSupported(
    _In_ const PS4_D3D11_DEVICE *Dev,
    _In_ const D3D11_1DDI_VIDEO_DECODER_DESC *Desc)
{
    return Dev != NULL && Dev->HasUvdDecode && Dev->UvdTransport != NULL &&
           Desc != NULL && Ps4VideoProfileSupported(&Desc->Guid) &&
           Desc->OutputFormat == DXGI_FORMAT_NV12 &&
           Ps4UvdVideoDimensionsSupported(
               Desc->SampleWidth, Desc->SampleHeight,
               Ps4KmtUvdSupportsHd(Dev->UvdTransport) != FALSE);
}

static HRESULT
Ps4VideoStatus(NTSTATUS Status)
{
    if (Status == STATUS_SUCCESS)
        return S_OK;
    return Status < 0 ? HRESULT_FROM_NT(Status) : E_UNEXPECTED;
}

static LONG APIENTRY
Ps4VideoEscape(
    _In_ PVOID Context,
    _Inout_updates_bytes_(Bytes) PVOID Data,
    _In_ ULONG Bytes,
    _In_ BOOL HardwareAccess)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)Context;
    D3DDDICB_ESCAPE Escape = {0};
    HRESULT Hr;

    if (Dev == NULL || Dev->Adapter == NULL ||
        Dev->KTCallbacks.pfnEscapeCb == NULL)
        return STATUS_NOT_SUPPORTED;
    Escape.hDevice = Dev->hRTDevice.handle;
    Escape.Flags.HardwareAccess = HardwareAccess != FALSE;
    Escape.pPrivateDriverData = Data;
    Escape.PrivateDriverDataSize = Bytes;
    Hr = Dev->KTCallbacks.pfnEscapeCb(
        Dev->Adapter->hRTAdapter.handle, &Escape);
    if (SUCCEEDED(Hr))
        return STATUS_SUCCESS;
    if (Hr == E_NOTIMPL)
        return STATUS_NOT_SUPPORTED;
    if (Hr == E_INVALIDARG)
        return STATUS_INVALID_PARAMETER;
    return (Hr & FACILITY_NT_BIT) != 0 ?
        (LONG)(Hr & ~FACILITY_NT_BIT) : STATUS_UNSUCCESSFUL;
}

static VOID APIENTRY
Ps4VideoGetProfileCount(
    _In_ D3D10DDI_HDEVICE hDevice,
    _Out_ UINT *Count)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    *Count = Dev != NULL && Dev->HasUvdDecode && Dev->UvdTransport != NULL ? 1U : 0;
}

static VOID APIENTRY
Ps4VideoGetProfile(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ UINT Index,
    _Out_ GUID *Profile)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (Dev == NULL || Dev->UvdTransport == NULL || Index != 0 || Profile == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    *Profile = Ps4H264Profile;
}

static VOID APIENTRY
Ps4VideoCheckFormat(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const GUID *Profile,
    _In_ DXGI_FORMAT Format,
    _Out_ BOOL *Supported)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    *Supported = Dev != NULL && Dev->UvdTransport != NULL &&
                 Ps4VideoProfileSupported(Profile) &&
                 Format == DXGI_FORMAT_NV12;
}

static VOID APIENTRY
Ps4VideoGetConfigCount(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDI_VIDEO_DECODER_DESC *Desc,
    _Out_ UINT *Count)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    *Count = Ps4VideoDescSupported(Dev, Desc) ? 1U : 0;
}

static VOID APIENTRY
Ps4VideoGetConfig(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDI_VIDEO_DECODER_DESC *Desc,
    _In_ UINT Index,
    _Out_ D3D11_1DDI_VIDEO_DECODER_CONFIG *Config)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (!Ps4VideoDescSupported(Dev, Desc) || Index != 0 || Config == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    ZeroMemory(Config, sizeof(*Config));
    Config->guidConfigBitstreamEncryption = Ps4NoEncryption;
    Config->guidConfigMBcontrolEncryption = Ps4NoEncryption;
    Config->guidConfigResidDiffEncryption = Ps4NoEncryption;
    Config->ConfigBitstreamRaw = 2;
    Config->ConfigMinRenderTargetBuffCount = 5;
}

static VOID APIENTRY
Ps4VideoGetBufferTypeCount(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDI_VIDEO_DECODER_DESC *Desc,
    _Out_ UINT *Count)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    *Count = Ps4VideoDescSupported(Dev, Desc) ? ARRAYSIZE(Ps4VideoBuffers) : 0;
}

static VOID APIENTRY
Ps4VideoGetBufferInfo(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDI_VIDEO_DECODER_DESC *Desc,
    _In_ UINT Index,
    _Out_ D3D11_1DDI_VIDEO_DECODER_BUFFER_INFO *Info)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    if (!Ps4VideoDescSupported(Dev, Desc) ||
        Index >= ARRAYSIZE(Ps4VideoBuffers) || Info == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    Info->Type = Ps4VideoBuffers[Index].Type;
    Info->Size = Ps4VideoBuffers[Index].Size;
    Info->Usage = D3D10_DDI_USAGE_DYNAMIC;
}

static SIZE_T APIENTRY
Ps4VideoCalcDecoderSize(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDIARG_CREATEVIDEODECODER *Args)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    return Ps4VideoDescSupported(Dev, Args != NULL ? &Args->Desc : NULL) ?
        sizeof(PS4_D3D11_VIDEO_DECODER) : 0;
}

static HRESULT APIENTRY
Ps4VideoCreateDecoder(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDIARG_CREATEVIDEODECODER *Args,
    _In_ D3D11_1DDI_HDECODE hDecode,
    _In_ D3D11_1DDI_HRTDECODE RuntimeDecode)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_VIDEO_DECODER *State =
        (PS4_D3D11_VIDEO_DECODER *)hDecode.pDrvPrivate;
    ULONG CodedWidth, CodedHeight;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(RuntimeDecode);
    if (State == NULL || !Ps4VideoDescSupported(Dev, Args != NULL ? &Args->Desc : NULL) ||
        Dev->ActiveVideoDecoder != NULL ||
        Args->Config.ConfigBitstreamRaw != 2 ||
        !IsEqualGUID(&Args->Config.guidConfigBitstreamEncryption, &Ps4NoEncryption) ||
        !IsEqualGUID(&Args->Config.guidConfigMBcontrolEncryption, &Ps4NoEncryption) ||
        !IsEqualGUID(&Args->Config.guidConfigResidDiffEncryption, &Ps4NoEncryption))
        return E_INVALIDARG;

    ZeroMemory(State, sizeof(*State));
    State->Desc = Args->Desc;
    State->Config = Args->Config;
    State->Sequence.Data = State->SequenceData;
    State->Sequence.Capacity = sizeof(State->SequenceData);
    CodedWidth = (Args->Desc.SampleWidth + 15U) & ~15U;
    CodedHeight = (Args->Desc.SampleHeight + 15U) & ~15U;
    State->PackedNv12Bytes =
        (ULONG)Ps4UvdGetPackedNv12Bytes(
            Args->Desc.SampleWidth, Args->Desc.SampleHeight);
    if (State->PackedNv12Bytes == 0)
        return E_INVALIDARG;
    State->PackedNv12 = (BYTE *)Ps4Alloc(State->PackedNv12Bytes);
    if (State->PackedNv12 == NULL)
        return E_OUTOFMEMORY;

    Status = Ps4KmtUvdOpenDecoder(
        Dev->UvdTransport, CodedWidth, CodedHeight,
        Args->Desc.SampleWidth, Args->Desc.SampleHeight,
        PS4_UVD_H264_MAX_TRANSFER_BYTES, &State->Decoder);
    if (Status < 0)
    {
        Ps4Free(State->PackedNv12);
        State->PackedNv12 = NULL;
        return Ps4VideoStatus(Status);
    }
    State->FrameResult = DXGI_ERROR_INVALID_CALL;
    Dev->ActiveVideoDecoder = State;
    return S_OK;
}

static VOID APIENTRY
Ps4VideoDestroyDecoder(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ D3D11_1DDI_HDECODE hDecode)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_VIDEO_DECODER *State =
        (PS4_D3D11_VIDEO_DECODER *)hDecode.pDrvPrivate;
    if (Dev == NULL || State == NULL)
        return;
    (VOID)Ps4KmtUvdCloseDecoder(&State->Decoder);
    if (State->PackedNv12 != NULL)
        Ps4Free(State->PackedNv12);
    if (Dev->ActiveVideoDecoder == State)
        Dev->ActiveVideoDecoder = NULL;
    ZeroMemory(State, sizeof(*State));
}

static SIZE_T APIENTRY
Ps4VideoCalcOutputViewSize(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *Args)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    return Dev != NULL && Args != NULL && Args->hDrvResource.pDrvPrivate != NULL ?
        sizeof(PS4_D3D11_VIDEO_OUTPUT_VIEW) : 0;
}

static HRESULT APIENTRY
Ps4VideoCreateOutputView(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ const D3D11_1DDIARG_CREATEVIDEODECODEROUTPUTVIEW *Args,
    _In_ D3D11_1DDI_HVIDEODECODEROUTPUTVIEW hView,
    _In_ D3D11_1DDI_HRTVIDEODECODEROUTPUTVIEW RuntimeView)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_VIDEO_OUTPUT_VIEW *View =
        (PS4_D3D11_VIDEO_OUTPUT_VIEW *)hView.pDrvPrivate;
    PS4_D3D11_RESOURCE *Resource =
        Args != NULL ? (PS4_D3D11_RESOURCE *)Args->hDrvResource.pDrvPrivate : NULL;

    UNREFERENCED_PARAMETER(RuntimeView);
    if (Dev == NULL || Dev->UvdTransport == NULL || View == NULL ||
        Resource == NULL || Resource->DxgiFormat != DXGI_FORMAT_NV12 ||
        !Ps4VideoProfileSupported(&Args->DecodeProfile) ||
        Args->FirstArraySlice >= Resource->ArraySize ||
        Args->ArraySize != 1 || Args->MipSlice != 0)
        return E_INVALIDARG;
    View->Resource = Resource;
    View->ResourceHandle = Args->hDrvResource;
    View->Subresource =
        Args->MipSlice + Args->FirstArraySlice * Resource->MipLevels;
    View->DecodeProfile = Args->DecodeProfile;
    return S_OK;
}

static VOID APIENTRY
Ps4VideoDestroyOutputView(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ D3D11_1DDI_HVIDEODECODEROUTPUTVIEW hView)
{
    UNREFERENCED_PARAMETER(hDevice);
    if (hView.pDrvPrivate != NULL)
        ZeroMemory(hView.pDrvPrivate, sizeof(PS4_D3D11_VIDEO_OUTPUT_VIEW));
}

static HRESULT APIENTRY
Ps4VideoBeginFrame(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ D3D11_1DDI_HDECODE hDecode,
    _In_ const D3D11_1DDIARG_VIDEODECODERBEGINFRAME *Args)
{
    PS4_D3D11_VIDEO_DECODER *State =
        (PS4_D3D11_VIDEO_DECODER *)hDecode.pDrvPrivate;
    PS4_D3D11_VIDEO_OUTPUT_VIEW *View =
        Args != NULL ?
            (PS4_D3D11_VIDEO_OUTPUT_VIEW *)Args->hOutputView.pDrvPrivate : NULL;

    UNREFERENCED_PARAMETER(hDevice);
    if (State == NULL || View == NULL || State->Begun ||
        (Args->ContentKeySize != 0 || Args->pContentKey != NULL) ||
        !IsEqualGUID(&View->DecodeProfile, &State->Desc.Guid))
        return E_INVALIDARG;
    State->OutputView = Args->hOutputView;
    State->Begun = TRUE;
    State->FrameResult = DXGI_ERROR_INVALID_CALL;
    return S_OK;
}

static VOID APIENTRY
Ps4VideoEndFrame(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ D3D11_1DDI_HDECODE hDecode)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_VIDEO_DECODER *State =
        (PS4_D3D11_VIDEO_DECODER *)hDecode.pDrvPrivate;
    if (State == NULL)
        return;
    if (FAILED(State->FrameResult))
        Ps4SetError(Dev, State->FrameResult);
    State->Begun = FALSE;
    State->OutputView.pDrvPrivate = NULL;
}

static D3DDDIFORMAT
Ps4VideoBufferFormat(_In_ D3D11_1DDI_VIDEO_DECODER_BUFFER_TYPE Type)
{
    UINT Index;
    for (Index = 0; Index < ARRAYSIZE(Ps4VideoBuffers); ++Index)
    {
        if (Ps4VideoBuffers[Index].Type == Type)
            return Ps4VideoBuffers[Index].Format;
    }
    return D3DDDIFMT_UNKNOWN;
}

static HRESULT APIENTRY
Ps4VideoSubmitBuffers(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ D3D11_1DDI_HDECODE hDecode,
    _In_ UINT Count,
    _In_reads_(Count) const D3D11_1DDI_VIDEO_DECODER_BUFFER_DESC *Buffers)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_VIDEO_DECODER *State =
        (PS4_D3D11_VIDEO_DECODER *)hDecode.pDrvPrivate;
    PS4_D3D11_VIDEO_OUTPUT_VIEW *View;
    PS4_D3D11_RESOURCE *Resource;
    PS4_UVD_DXVA_MAPPING Mappings[ARRAYSIZE(Ps4VideoBuffers)];
    DXVADDI_DECODEBUFFERDESC DecodeBuffers[ARRAYSIZE(Ps4VideoBuffers)];
    D3D10DDI_MAPPED_SUBRESOURCE Mapped;
    PS4_UVD_NV12_MEMORY Nv12 = {0};
    UINT MappedCount = 0, Index;
    HRESULT Hr = S_OK;
    NTSTATUS Status;

    if (Dev == NULL || State == NULL || !State->Begun ||
        Count != ARRAYSIZE(Ps4VideoBuffers) || Buffers == NULL ||
        State->OutputView.pDrvPrivate == NULL)
        return E_INVALIDARG;
    View = (PS4_D3D11_VIDEO_OUTPUT_VIEW *)State->OutputView.pDrvPrivate;
    Resource = View->Resource;
    if (Resource == NULL ||
        View->Subresource >= Resource->SubresourceCount ||
        Resource->DxgiFormat != DXGI_FORMAT_NV12)
        return E_INVALIDARG;
    ZeroMemory(Mappings, sizeof(Mappings));
    ZeroMemory(DecodeBuffers, sizeof(DecodeBuffers));

    for (Index = 0; Index < Count; ++Index)
    {
        D3D10DDI_HRESOURCE BufferHandle = Buffers[Index].hResource;
        PS4_D3D11_RESOURCE *Buffer =
            (PS4_D3D11_RESOURCE *)BufferHandle.pDrvPrivate;
        D3DDDIFORMAT Format = Ps4VideoBufferFormat(Buffers[Index].BufferType);
        D3D10DDI_MAPPED_SUBRESOURCE BufferMap = {0};

        if (Buffer == NULL || Format == D3DDDIFMT_UNKNOWN ||
            Buffers[Index].pIV != NULL || Buffers[Index].IVSize != 0 ||
            Buffers[Index].PartialEncryption != FALSE)
        {
            Hr = E_INVALIDARG;
            goto Cleanup;
        }
        Ps4ResourceMap(hDevice, BufferHandle, 0, D3D10_DDI_MAP_READ,
                       0, &BufferMap);
        if (BufferMap.pData == NULL)
        {
            Hr = E_FAIL;
            goto Cleanup;
        }
        if (Buffers[Index].DataOffset > Buffer->ByteSize ||
            Buffers[Index].DataSize >
                Buffer->ByteSize - Buffers[Index].DataOffset)
        {
            Ps4ResourceUnmap(hDevice, BufferHandle, 0);
            Hr = E_INVALIDARG;
            goto Cleanup;
        }
        Mappings[MappedCount] = (PS4_UVD_DXVA_MAPPING){
            .Data = BufferMap.pData,
            .Bytes = Buffer->ByteSize,
            .Format = Format
        };
        DecodeBuffers[MappedCount].hBuffer =
            (VOID *)(ULONG_PTR)BufferMap.pData;
        DecodeBuffers[MappedCount].CompressedBufferType = Format;
        DecodeBuffers[MappedCount].BufferIndex = Buffers[Index].BufferIndex;
        DecodeBuffers[MappedCount].DataOffset = Buffers[Index].DataOffset;
        DecodeBuffers[MappedCount].DataSize = Buffers[Index].DataSize;
        DecodeBuffers[MappedCount].FirstMBaddress = Buffers[Index].FirstMBaddress;
        DecodeBuffers[MappedCount].NumMBsInBuffer = Buffers[Index].NumMBsInBuffer;
        DecodeBuffers[MappedCount].Width = Buffers[Index].Width;
        DecodeBuffers[MappedCount].Height = Buffers[Index].Height;
        DecodeBuffers[MappedCount].Stride = Buffers[Index].Stride;
        DecodeBuffers[MappedCount].ReservedBits = Buffers[Index].ReservedBits;
        ++MappedCount;
    }

    Ps4ResourceMap(hDevice, View->ResourceHandle, View->Subresource,
                   D3D10_DDI_MAP_WRITE, 0, &Mapped);
    if (Mapped.pData == NULL)
    {
        Hr = E_FAIL;
        goto Cleanup;
    }
    Nv12.Bytes = Resource->ByteSize;
    Nv12.LumaPitch = Mapped.RowPitch;
    Nv12.ChromaPitch = Mapped.RowPitch;
    Nv12.ChromaOffset =
        Resource->Subresources[View->Subresource].Height * Mapped.RowPitch;
    Status = Ps4UvdExecuteDxvaH264(
        &State->Decoder, &State->Sequence,
        &(D3DDDIARG_DECODEEXECUTE){
            State,
            Count,
            DecodeBuffers
        },
        Mappings, Count, NULL, 0,
        State->PackedNv12, State->PackedNv12Bytes,
        Mapped.pData, &Nv12);
    Hr = Ps4VideoStatus(Status);

Cleanup:
    if (Mapped.pData != NULL)
    Ps4ResourceUnmap(hDevice, View->ResourceHandle, View->Subresource);
    while (MappedCount != 0)
    {
        --MappedCount;
        Ps4ResourceUnmap(hDevice, Buffers[MappedCount].hResource, 0);
    }
    State->FrameResult = Hr;
    return Hr;
}

static HRESULT APIENTRY
Ps4RetrieveSubObject(
    _In_ D3D10DDI_HDEVICE hDevice,
    _In_ UINT SubDevice,
    _In_ SIZE_T InputSize,
    _Inout_updates_bytes_(InputSize) VOID *Input,
    _In_ SIZE_T OutputSize,
    _Out_writes_bytes_(OutputSize) VOID *Output)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    static const D3DWDDM2_1DDI_VIDEODEVICEFUNCS VideoFunctions =
    {
        .pfnGetVideoDecoderProfileCount = Ps4VideoGetProfileCount,
        .pfnGetVideoDecoderProfile = Ps4VideoGetProfile,
        .pfnCheckVideoDecoderFormat = Ps4VideoCheckFormat,
        .pfnGetVideoDecoderConfigCount = Ps4VideoGetConfigCount,
        .pfnGetVideoDecoderConfig = Ps4VideoGetConfig,
        .pfnGetVideoDecoderBufferTypeCount = Ps4VideoGetBufferTypeCount,
        .pfnGetVideoDecoderBufferInfo = Ps4VideoGetBufferInfo,
        .pfnCalcPrivateVideoDecoderSize = Ps4VideoCalcDecoderSize,
        .pfnCreateVideoDecoder = Ps4VideoCreateDecoder,
        .pfnDestroyVideoDecoder = Ps4VideoDestroyDecoder,
        .pfnVideoDecoderBeginFrame = Ps4VideoBeginFrame,
        .pfnVideoDecoderEndFrame = Ps4VideoEndFrame,
        .pfnVideoDecoderSubmitBuffers = Ps4VideoSubmitBuffers,
        .pfnCalcPrivateVideoDecoderOutputViewSize = Ps4VideoCalcOutputViewSize,
        .pfnCreateVideoDecoderOutputView = Ps4VideoCreateOutputView,
        .pfnDestroyVideoDecoderOutputView = Ps4VideoDestroyOutputView,
    };

    if (Dev == NULL || !Dev->HasUvdDecode || Dev->UvdTransport == NULL ||
        Input == NULL || Output == NULL)
        return E_NOTIMPL;
    if (OutputSize != 0)
        ZeroMemory(Output, OutputSize);
    switch (SubDevice)
    {
        case D3DWDDM2_1DDI_VIDEO_FUNCTIONS:
        {
            D3DWDDM2_1DDI_VIDEO_INPUT *VideoInput =
                (D3DWDDM2_1DDI_VIDEO_INPUT *)Input;
            if (InputSize < sizeof(*VideoInput) ||
                VideoInput->pWDDM2_1VideoDeviceFuncs == NULL)
                return E_INVALIDARG;
            *VideoInput->pWDDM2_1VideoDeviceFuncs = VideoFunctions;
            return S_OK;
        }
        case D3DWDDM2_0DDI_VIDEO_FUNCTIONS:
        {
            D3DWDDM2_0DDI_VIDEO_INPUT *VideoInput =
                (D3DWDDM2_0DDI_VIDEO_INPUT *)Input;
            if (InputSize < sizeof(*VideoInput) ||
                VideoInput->pWDDM2_0VideoDeviceFuncs == NULL)
                return E_INVALIDARG;
            CopyMemory(VideoInput->pWDDM2_0VideoDeviceFuncs,
                       &VideoFunctions,
                       sizeof(*VideoInput->pWDDM2_0VideoDeviceFuncs));
            return S_OK;
        }
        case D3D11_1DDI_VIDEO_FUNCTIONS:
        {
            D3D11_1DDI_VIDEO_INPUT *VideoInput =
                (D3D11_1DDI_VIDEO_INPUT *)Input;
            if (InputSize < sizeof(*VideoInput) ||
                VideoInput->p11VideoDeviceFuncs == NULL)
                return E_INVALIDARG;
            CopyMemory(VideoInput->p11VideoDeviceFuncs,
                       &VideoFunctions,
                       sizeof(*VideoInput->p11VideoDeviceFuncs));
            return S_OK;
        }
        default:
            return E_NOTIMPL;
    }
}

/* ============================================================================
 * Device Lifecycle (CreateDevice / DestroyDevice)
 * ============================================================================ */

static VOID APIENTRY
Ps4DestroyDevice(D3D10DDI_HDEVICE hDevice)
{
    PS4_D3D11_DEVICE *Dev = (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_QUERY_PAGE *Lists[8];
    UINT i;

    if (Dev == NULL)
        return;

    if (Dev->UvdTransport != NULL)
    {
        Ps4KmtClose(Dev->UvdTransport);
        Dev->UvdTransport = NULL;
    }

    if (Dev->CommandOffset > 0)
    {
        Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_DESTROY, 1);
        (VOID)Ps4FlushCommandBuffer(Dev);
    }
    Ps4DestroyShaderVariant(Dev, &Dev->SoVariant);
    Ps4DeallocateStandalone(Dev, Dev->hTessRing);
    Dev->hTessRing = 0;
    Ps4DeallocateStandalone(Dev, Dev->hScratchRing);
    Dev->hScratchRing = 0;
    Dev->ScratchRingBytes = 0;
    Ps4DeallocateStandalone(Dev, Dev->PredicateUpload);
    for (i = 0; i < ARRAYSIZE(Dev->Uploads); ++i)
        Ps4DeallocateStandalone(Dev, Dev->Uploads[i].hAllocation);
    ZeroMemory(Dev->Uploads, sizeof(Dev->Uploads));
    Ps4DeallocateStandalone(Dev, Dev->hPointGsRing);
    Dev->hPointGsRing = 0;

    Ps4ReleaseEventBatch(Dev, Dev->QueuedEventBatch);
    Ps4ReleaseEventBatch(Dev, Dev->LastEventBatch);
    while (Dev->SpareEventBatches != NULL)
    {
        PS4_D3D11_EVENT_BATCH *Batch = Dev->SpareEventBatches;
        Dev->SpareEventBatches = Batch->Next;
        Ps4DeallocateStandalone(Dev, Batch->Allocation);
        Ps4Free(Batch);
    }

    Lists[0] = Dev->Occlusion.Head;
    Lists[1] = Dev->Occlusion.Spare;
    Lists[2] = Dev->PipelineStats.Head;
    Lists[3] = Dev->PipelineStats.Spare;
    Lists[4] = Dev->Timestamps.Head;
    Lists[5] = Dev->Timestamps.Spare;
    Lists[6] = Dev->SoStats.Head;
    Lists[7] = Dev->SoStats.Spare;
    for (i = 0; i < ARRAYSIZE(Lists); i++)
    {
        PS4_D3D11_QUERY_PAGE *Page = Lists[i];
        while (Page != NULL)
        {
            PS4_D3D11_QUERY_PAGE *Next = Page->Next;
            Ps4DeallocateStandalone(Dev, Page->Allocation);
            Ps4Free(Page);
            Page = Next;
        }
    }

    if (Dev->hContext != NULL && Dev->KTCallbacks.pfnDestroyContextCb != NULL)
    {
        D3DDDICB_DESTROYCONTEXT DestroyCtx;
        ZeroMemory(&DestroyCtx, sizeof(DestroyCtx));
        DestroyCtx.hContext = Dev->hContext;
        (VOID)Dev->KTCallbacks.pfnDestroyContextCb(Dev->hRTDevice.handle, &DestroyCtx);
        Dev->hContext = NULL;
    }

    Dev->pCommandBuffer = NULL;
    Dev->pAllocationList = NULL;
    Dev->pPatchLocationList = NULL;
}

static VOID
Ps4PopulateDeviceFuncs(D3D11DDI_DEVICEFUNCS *f)
{
    ZeroMemory(f, sizeof(*f));

    f->pfnDefaultConstantBufferUpdateSubresourceUP = Ps4ResourceUpdateSubresourceUP;
    f->pfnVsSetConstantBuffers = Ps4VsSetConstantBuffers;
    f->pfnPsSetShaderResources = Ps4PsSetShaderResources;
    f->pfnPsSetShader = Ps4PsSetShader;
    f->pfnPsSetSamplers = Ps4PsSetSamplers;
    f->pfnVsSetShader = Ps4VsSetShader;
    f->pfnDrawIndexed = Ps4DrawIndexed;
    f->pfnDraw = Ps4Draw;
    f->pfnDynamicIABufferMapNoOverwrite = Ps4ResourceMap;
    f->pfnDynamicIABufferUnmap = Ps4ResourceUnmap;
    f->pfnDynamicConstantBufferMapDiscard = Ps4ResourceMap;
    f->pfnDynamicIABufferMapDiscard = Ps4ResourceMap;
    f->pfnDynamicConstantBufferUnmap = Ps4ResourceUnmap;
    f->pfnPsSetConstantBuffers = Ps4PsSetConstantBuffers;
    f->pfnIaSetInputLayout = Ps4IaSetInputLayout;
    f->pfnIaSetVertexBuffers = Ps4IaSetVertexBuffers;
    f->pfnIaSetIndexBuffer = Ps4IaSetIndexBuffer;

    f->pfnDrawIndexedInstanced = Ps4DrawIndexedInstanced;
    f->pfnDrawInstanced = Ps4DrawInstanced;
    f->pfnDynamicResourceMapDiscard = Ps4ResourceMap;
    f->pfnDynamicResourceUnmap = Ps4ResourceUnmap;
    f->pfnGsSetConstantBuffers = Ps4GsSetConstantBuffers;
    f->pfnGsSetShader = Ps4GsSetShader;
    f->pfnIaSetTopology = Ps4IaSetTopology;
    f->pfnStagingResourceMap = Ps4ResourceMap;
    f->pfnStagingResourceUnmap = Ps4ResourceUnmap;
    f->pfnVsSetShaderResources = Ps4VsSetShaderResources;
    f->pfnVsSetSamplers = Ps4VsSetSamplers;
    f->pfnGsSetShaderResources = Ps4GsSetShaderResources;
    f->pfnGsSetSamplers = Ps4GsSetSamplers;
    f->pfnSetRenderTargets = Ps4SetRenderTargets;
    f->pfnShaderResourceViewReadAfterWriteHazard = Ps4ShaderResourceViewReadAfterWriteHazard;
    f->pfnResourceReadAfterWriteHazard = Ps4ResourceReadAfterWriteHazard;
    f->pfnSetBlendState = Ps4SetBlendState;
    f->pfnSetDepthStencilState = Ps4SetDepthStencilState;
    f->pfnSetRasterizerState = Ps4SetRasterizerState;
    f->pfnQueryEnd = Ps4QueryEnd;
    f->pfnQueryBegin = Ps4QueryBegin;
    f->pfnResourceCopyRegion = Ps4ResourceCopyRegion;
    f->pfnResourceUpdateSubresourceUP = Ps4ResourceUpdateSubresourceUP;
    f->pfnSoSetTargets = Ps4SoSetTargets;
    f->pfnDrawAuto = Ps4DrawAuto;
    f->pfnSetViewports = Ps4SetViewports;
    f->pfnSetScissorRects = Ps4SetScissorRects;
    f->pfnClearRenderTargetView = Ps4ClearRenderTargetView;
    f->pfnClearDepthStencilView = Ps4ClearDepthStencilView;
    f->pfnSetPredication = Ps4SetPredication;
    f->pfnQueryGetData = Ps4QueryGetData;
    f->pfnFlush = Ps4Flush;
    f->pfnGenMips = Ps4GenMips;
    f->pfnResourceCopy = Ps4ResourceCopy;
    f->pfnResourceResolveSubresource = Ps4ResourceResolveSubresource;

    f->pfnResourceMap = Ps4ResourceMap;
    f->pfnResourceUnmap = Ps4ResourceUnmap;
    f->pfnResourceIsStagingBusy = Ps4ResourceIsStagingBusy;
    f->pfnRelocateDeviceFuncs = Ps4RelocateDeviceFuncs;
    f->pfnCalcPrivateResourceSize = Ps4CalcPrivateResourceSize;
    f->pfnCalcPrivateOpenedResourceSize = Ps4CalcPrivateOpenedResourceSize;
    f->pfnCreateResource = Ps4CreateResource;
    f->pfnOpenResource = Ps4OpenResource;
    f->pfnDestroyResource = Ps4DestroyResource;
    f->pfnCalcPrivateShaderResourceViewSize = Ps4CalcPrivateShaderResourceViewSize;
    f->pfnCreateShaderResourceView = Ps4CreateShaderResourceView;
    f->pfnDestroyShaderResourceView = Ps4DestroyShaderResourceView;
    f->pfnCalcPrivateRenderTargetViewSize = Ps4CalcPrivateRenderTargetViewSize;
    f->pfnCreateRenderTargetView = Ps4CreateRenderTargetView;
    f->pfnDestroyRenderTargetView = Ps4DestroyRenderTargetView;
    f->pfnCalcPrivateDepthStencilViewSize = Ps4CalcPrivateDepthStencilViewSize;
    f->pfnCreateDepthStencilView = Ps4CreateDepthStencilView;
    f->pfnDestroyDepthStencilView = Ps4DestroyDepthStencilView;
    f->pfnCalcPrivateElementLayoutSize = Ps4CalcPrivateElementLayoutSize;
    f->pfnCreateElementLayout = Ps4CreateElementLayout;
    f->pfnDestroyElementLayout = Ps4DestroyElementLayout;
    f->pfnCalcPrivateBlendStateSize = Ps4CalcPrivateBlendStateSize;
    f->pfnCreateBlendState = Ps4CreateBlendState;
    f->pfnDestroyBlendState = Ps4DestroyBlendState;
    f->pfnCalcPrivateDepthStencilStateSize = Ps4CalcPrivateDepthStencilStateSize;
    f->pfnCreateDepthStencilState = Ps4CreateDepthStencilState;
    f->pfnDestroyDepthStencilState = Ps4DestroyDepthStencilState;
    f->pfnCalcPrivateRasterizerStateSize = Ps4CalcPrivateRasterizerStateSize;
    f->pfnCreateRasterizerState = Ps4CreateRasterizerState;
    f->pfnDestroyRasterizerState = Ps4DestroyRasterizerState;
    f->pfnCalcPrivateShaderSize = Ps4CalcPrivateShaderSize;
    f->pfnCreateVertexShader = Ps4CreateVertexShader;
    f->pfnCreateGeometryShader = Ps4CreateGeometryShader;
    f->pfnCreatePixelShader = Ps4CreatePixelShader;
    f->pfnCalcPrivateGeometryShaderWithStreamOutput = Ps4CalcPrivateGeometryShaderWithStreamOutput;
    f->pfnCreateGeometryShaderWithStreamOutput = Ps4CreateGeometryShaderWithStreamOutput;
    f->pfnDestroyShader = Ps4DestroyShader;
    f->pfnCalcPrivateSamplerSize = Ps4CalcPrivateSamplerSize;
    f->pfnCreateSampler = Ps4CreateSampler;
    f->pfnDestroySampler = Ps4DestroySampler;
    f->pfnCalcPrivateQuerySize = Ps4CalcPrivateQuerySize;
    f->pfnCreateQuery = Ps4CreateQuery;
    f->pfnDestroyQuery = Ps4DestroyQuery;

    f->pfnCheckFormatSupport = Ps4CheckFormatSupport;
    f->pfnCheckMultisampleQualityLevels = Ps4CheckMultisampleQualityLevels;
    f->pfnCheckCounterInfo = Ps4CheckCounterInfo;
    f->pfnCheckCounter = Ps4CheckCounter;

    f->pfnDestroyDevice = Ps4DestroyDevice;
    f->pfnSetTextFilterSize = Ps4NoopSetTextFilterSize;

    f->pfnResourceConvert = Ps4ResourceConvert;
    f->pfnResourceConvertRegion = Ps4ResourceConvertRegion;

    f->pfnDrawIndexedInstancedIndirect = Ps4DrawIndexedInstancedIndirect;
    f->pfnDrawInstancedIndirect = Ps4DrawInstancedIndirect;
    f->pfnCommandListExecute = Ps4CommandListExecute;
    f->pfnHsSetShaderResources = Ps4HsSetShaderResources;
    f->pfnHsSetShader = Ps4HsSetShader;
    f->pfnHsSetSamplers = Ps4HsSetSamplers;
    f->pfnHsSetConstantBuffers = Ps4HsSetConstantBuffers;
    f->pfnDsSetShaderResources = Ps4DsSetShaderResources;
    f->pfnDsSetShader = Ps4DsSetShader;
    f->pfnDsSetSamplers = Ps4DsSetSamplers;
    f->pfnDsSetConstantBuffers = Ps4DsSetConstantBuffers;
    f->pfnCreateHullShader = Ps4CreateHullShader;
    f->pfnCreateDomainShader = Ps4CreateDomainShader;
    f->pfnCheckDeferredContextHandleSizes = Ps4CheckDeferredContextHandleSizes;
    f->pfnCalcDeferredContextHandleSize = Ps4CalcDeferredContextHandleSize;
    f->pfnCalcPrivateDeferredContextSize = Ps4CalcPrivateDeferredContextSize;
    f->pfnCreateDeferredContext = Ps4CreateDeferredContext;
    f->pfnAbandonCommandList = Ps4AbandonCommandList;
    f->pfnCalcPrivateCommandListSize = Ps4CalcPrivateCommandListSize;
    f->pfnCreateCommandList = Ps4CreateCommandList;
    f->pfnDestroyCommandList = Ps4DestroyCommandList;
    f->pfnCalcPrivateTessellationShaderSize = Ps4CalcPrivateTessellationShaderSize;
    f->pfnPsSetShaderWithIfaces = Ps4PsSetShaderWithIfaces;
    f->pfnVsSetShaderWithIfaces = Ps4VsSetShaderWithIfaces;
    f->pfnGsSetShaderWithIfaces = Ps4GsSetShaderWithIfaces;
    f->pfnHsSetShaderWithIfaces = Ps4HsSetShaderWithIfaces;
    f->pfnDsSetShaderWithIfaces = Ps4DsSetShaderWithIfaces;
    f->pfnCsSetShaderWithIfaces = Ps4CsSetShaderWithIfaces;
    f->pfnCreateComputeShader = Ps4CreateComputeShader;
    f->pfnCsSetShader = Ps4CsSetShader;
    f->pfnCsSetShaderResources = Ps4CsSetShaderResources;
    f->pfnCsSetSamplers = Ps4CsSetSamplers;
    f->pfnCsSetConstantBuffers = Ps4CsSetConstantBuffers;
    f->pfnCalcPrivateUnorderedAccessViewSize = Ps4CalcPrivateUnorderedAccessViewSize;
    f->pfnCreateUnorderedAccessView = Ps4CreateUnorderedAccessView;
    f->pfnDestroyUnorderedAccessView = Ps4DestroyUnorderedAccessView;
    f->pfnClearUnorderedAccessViewUint = Ps4ClearUnorderedAccessViewUint;
    f->pfnClearUnorderedAccessViewFloat = Ps4ClearUnorderedAccessViewFloat;
    f->pfnCsSetUnorderedAccessViews = Ps4CsSetUnorderedAccessViews;
    f->pfnDispatch = Ps4Dispatch;
    f->pfnDispatchIndirect = Ps4DispatchIndirect;
    f->pfnSetResourceMinLOD = Ps4SetResourceMinLod;
    f->pfnCopyStructureCount = Ps4CopyStructureCount;

    f->pfnRecycleCommandList = Ps4RecycleCommandList;
    f->pfnRecycleCreateCommandList = Ps4RecycleCreateCommandList;
    f->pfnRecycleCreateDeferredContext = Ps4RecycleCreateDeferredContext;
    f->pfnRecycleDestroyCommandList = Ps4DestroyCommandList;
}

static VOID
Ps4SetConstantBuffers11_1(
    PS4_D3D11_DEVICE *Dev,
    PS4_D3D11_RESOURCE **Bindings,
    UINT *FirstConstants,
    UINT *NumConstants,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *First,
    const UINT *Num)
{
    UINT i;

    for (i = 0; i < NumBuffers; ++i)
    {
        UINT Slot = StartSlot + i;
        UINT FirstConstant = First != NULL ? First[i] : 0U;
        UINT Count = Num != NULL ? Num[i] : UINT_MAX;

        if (Slot >= PS4_D3D11_MAX_CBS)
            continue;
        Bindings[Slot] = Buffers != NULL ?
            (PS4_D3D11_RESOURCE *)Buffers[i].pDrvPrivate : NULL;
        FirstConstants[Slot] = FirstConstant;
        NumConstants[Slot] = Count;
        if (Bindings[Slot] != NULL)
        {
            UINT Offset, Size;
            if (!Ps4ResolveConstantBufferRange(
                    Bindings[Slot], FirstConstant, Count,
                    &Offset, &Size))
                Ps4SetError(Dev, E_INVALIDARG);
        }
    }
}

static VOID APIENTRY
Ps4VsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->VsConstantBuffers,
        Dev->VsConstantFirst,
        Dev->VsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4PsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->PsConstantBuffers,
        Dev->PsConstantFirst,
        Dev->PsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4GsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->GsConstantBuffers,
        Dev->GsConstantFirst,
        Dev->GsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4HsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->HsConstantBuffers,
        Dev->HsConstantFirst,
        Dev->HsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4DsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->DsConstantBuffers,
        Dev->DsConstantFirst,
        Dev->DsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4CsSetConstantBuffers11_1(
    D3D10DDI_HDEVICE hDevice,
    UINT StartSlot,
    UINT NumBuffers,
    const D3D10DDI_HRESOURCE *Buffers,
    const UINT *FirstConstant,
    const UINT *NumConstants)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if (Dev == NULL)
        return;
    Ps4SetConstantBuffers11_1(
        Dev,
        Dev->CsConstantBuffers,
        Dev->CsConstantFirst,
        Dev->CsConstantCount,
        StartSlot, NumBuffers, Buffers,
        FirstConstant, NumConstants);
}

static VOID APIENTRY
Ps4ResourceCopyRegion11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE DstResource,
    UINT DstSubresource,
    UINT DstX,
    UINT DstY,
    UINT DstZ,
    D3D10DDI_HRESOURCE SrcResource,
    UINT SrcSubresource,
    const D3D10_DDI_BOX *SrcBox,
    UINT CopyFlags)
{
    (VOID)CopyFlags;
    Ps4ResourceCopyRegion(
        hDevice, DstResource, DstSubresource,
        DstX, DstY, DstZ, SrcResource,
        SrcSubresource, SrcBox);
}

static VOID APIENTRY
Ps4ResourceConvertRegion11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE DstResource,
    UINT DstSubresource,
    UINT DstX,
    UINT DstY,
    UINT DstZ,
    D3D10DDI_HRESOURCE SrcResource,
    UINT SrcSubresource,
    const D3D10_DDI_BOX *SrcBox,
    UINT CopyFlags)
{
    (VOID)CopyFlags;
    Ps4ResourceConvertRegion(
        hDevice, DstResource, DstSubresource,
        DstX, DstY, DstZ, SrcResource,
        SrcSubresource, SrcBox);
}

static VOID APIENTRY
Ps4ResourceUpdateSubresourceUP11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE Resource,
    UINT Subresource,
    const D3D10_DDI_BOX *Box,
    const VOID *Data,
    UINT RowPitch,
    UINT DepthPitch,
    UINT CopyFlags)
{
    (VOID)CopyFlags;
    Ps4ResourceUpdateSubresourceUP(
        hDevice, Resource, Subresource,
        Box, Data, RowPitch, DepthPitch);
}

static BOOL APIENTRY
Ps4Flush11_1(D3D10DDI_HDEVICE hDevice, UINT FlushFlags)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;

    if ((FlushFlags &
         ~(D3D11_1DDI_FLUSH_UNLESS_NO_COMMANDS |
           D3DWDDM1_3DDI_TRIM_MEMORY)) != 0)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return FALSE;
    }
    if ((FlushFlags & D3D11_1DDI_FLUSH_UNLESS_NO_COMMANDS) &&
        Dev != NULL && Dev->CommandOffset == 0)
        return TRUE;
    if (Dev == NULL)
        return FALSE;
    Ps4UmdStatsAdd(PS4_UMD_STAT_FLUSH_API, Dev->CommandOffset != 0);
    return SUCCEEDED(Ps4FlushCommandBuffer(Dev));
}

static VOID APIENTRY
Ps4RelocateDeviceFuncs11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D11_1DDI_DEVICEFUNCS *Functions)
{
    (VOID)hDevice;
    (VOID)Functions;
}

static SIZE_T APIENTRY
Ps4CalcPrivateRasterizerStateSize11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11_1_DDI_RASTERIZER_DESC *Description)
{
    (VOID)Description;
    return Ps4CalcPrivateRasterizerStateSize(
        hDevice, NULL);
}

static VOID APIENTRY
Ps4CreateRasterizerState11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11_1_DDI_RASTERIZER_DESC *Description,
    D3D10DDI_HRASTERIZERSTATE hRasterizerState,
    D3D10DDI_HRTRASTERIZERSTATE hRuntimeRasterizerState)
{
    D3D10_DDI_RASTERIZER_DESC Legacy = {0};

    if (Description == NULL)
    {
        Ps4SetError(
            (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
            E_INVALIDARG);
        return;
    }
    Legacy.FillMode = Description->FillMode;
    Legacy.CullMode = Description->CullMode;
    Legacy.FrontCounterClockwise =
        Description->FrontCounterClockwise;
    Legacy.DepthBias = Description->DepthBias;
    Legacy.DepthBiasClamp = Description->DepthBiasClamp;
    Legacy.SlopeScaledDepthBias =
        Description->SlopeScaledDepthBias;
    Legacy.DepthClipEnable = Description->DepthClipEnable;
    Legacy.ScissorEnable = Description->ScissorEnable;
    Legacy.MultisampleEnable = Description->MultisampleEnable;
    Legacy.AntialiasedLineEnable =
        Description->AntialiasedLineEnable;
    if (Description->ForcedSampleCount != 0)
    {
        Ps4SetError(
            (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
            E_NOTIMPL);
        return;
    }
    Ps4CreateRasterizerState(
        hDevice, &Legacy, hRasterizerState,
        hRuntimeRasterizerState);
}

static SIZE_T APIENTRY
Ps4CalcPrivateBlendStateSize11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11_1_DDI_BLEND_DESC *Description)
{
    (VOID)hDevice;
    (VOID)Description;
    return sizeof(PS4_D3D11_BLEND_STATE);
}

static VOID APIENTRY
Ps4CreateBlendState11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11_1_DDI_BLEND_DESC *Description,
    D3D10DDI_HBLENDSTATE hBlendState,
    D3D10DDI_HRTBLENDSTATE hRuntimeBlendState)
{
    D3D10_1_DDI_BLEND_DESC Legacy = {0};
    UINT i;

    if (Description == NULL)
    {
        Ps4SetError(
            (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
            E_INVALIDARG);
        return;
    }
    Legacy.AlphaToCoverageEnable =
        Description->AlphaToCoverageEnable;
    Legacy.IndependentBlendEnable =
        Description->IndependentBlendEnable;
    for (i = 0;
         i < D3D10_DDI_SIMULTANEOUS_RENDER_TARGET_COUNT;
         ++i)
    {
        const D3D11_1_DDI_RENDER_TARGET_BLEND_DESC *Source =
            &Description->RenderTarget[i];
        D3D10_DDI_RENDER_TARGET_BLEND_DESC1 *Target =
            &Legacy.RenderTarget[i];

        if (Source->LogicOpEnable)
        {
            Ps4SetError(
                (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
                E_NOTIMPL);
            return;
        }
        Target->BlendEnable = Source->BlendEnable;
        Target->SrcBlend = Source->SrcBlend;
        Target->DestBlend = Source->DestBlend;
        Target->BlendOp = Source->BlendOp;
        Target->SrcBlendAlpha = Source->SrcBlendAlpha;
        Target->DestBlendAlpha = Source->DestBlendAlpha;
        Target->BlendOpAlpha = Source->BlendOpAlpha;
        Target->RenderTargetWriteMask =
            Source->RenderTargetWriteMask;
    }
    Ps4CreateBlendState(
        hDevice, &Legacy, hBlendState, hRuntimeBlendState);
}

static SIZE_T APIENTRY
Ps4CalcPrivateShaderSize11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    (VOID)Signatures;
    return Ps4CalcPrivateShaderSize(hDevice, Code, NULL);
}

static VOID APIENTRY
Ps4CreateVertexShader11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    Ps4CreateVertexShaderCommon(
        hDevice, Code, hShader, hRuntimeShader,
        NULL, Signatures);
}

static VOID APIENTRY
Ps4CreateGeometryShader11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    Ps4CreateGeometryShaderCommon(
        hDevice, Code, hShader, hRuntimeShader,
        NULL, Signatures);
}

static VOID APIENTRY
Ps4CreatePixelShader11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    Ps4CreatePixelShaderCommon(
        hDevice, Code, hShader, hRuntimeShader,
        NULL, Signatures);
}

static SIZE_T APIENTRY
Ps4CalcPrivateGeometryShaderWithStreamOutput11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *Create,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    (VOID)Signatures;
    return Ps4CalcPrivateGeometryShaderWithStreamOutput(
        hDevice, Create, NULL);
}

static VOID APIENTRY
Ps4CreateGeometryShaderWithStreamOutput11_1(
    D3D10DDI_HDEVICE hDevice,
    const D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *Create,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_STAGE_IO_SIGNATURES *Signatures)
{
    Ps4CreateGeometryShaderWithStreamOutputCommon(
        hDevice, Create, hShader, hRuntimeShader,
        NULL, Signatures);
}

static VOID
Ps4CreateTessShader11_1(
    D3D10DDI_HDEVICE hDevice,
    PS4_GCN_STAGE Stage,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *Signatures)
{
    D3D11_1DDIARG_STAGE_IO_SIGNATURES Io;

    ZeroMemory(&Io, sizeof(Io));
    if (Signatures != NULL)
    {
        Io.pInputSignature = Signatures->pInputSignature;
        Io.NumInputSignatureEntries = Signatures->NumInputSignatureEntries;
        Io.pOutputSignature = Signatures->pOutputSignature;
        Io.NumOutputSignatureEntries = Signatures->NumOutputSignatureEntries;
    }
    Ps4CreateTessShaderCommon(hDevice, Stage, Code, hShader, NULL, &Io);
}

static VOID APIENTRY
Ps4CreateHullShader11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *Signatures)
{
    (VOID)hRuntimeShader;
    Ps4CreateTessShader11_1(hDevice, PS4_GCN_STAGE_HS, Code, hShader, Signatures);
}

static VOID APIENTRY
Ps4CreateDomainShader11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRuntimeShader,
    const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *Signatures)
{
    (VOID)hRuntimeShader;
    Ps4CreateTessShader11_1(hDevice, PS4_GCN_STAGE_DS, Code, hShader, Signatures);
}

static SIZE_T APIENTRY
Ps4CalcPrivateTessellationShaderSize11_1(
    D3D10DDI_HDEVICE hDevice,
    const UINT *Code,
    const D3D11_1DDIARG_TESSELLATION_IO_SIGNATURES *Signatures)
{
    (VOID)Signatures;
    return Ps4CalcPrivateTessellationShaderSize(
        hDevice, Code, NULL);
}

static VOID APIENTRY
Ps4Discard11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D11DDI_HANDLETYPE HandleType,
    VOID *ResourceOrView,
    const D3D10_DDI_RECT *Rects,
    UINT NumRects)
{
    (VOID)hDevice;
    (VOID)HandleType;
    (VOID)Rects;
    (VOID)NumRects;
    if (ResourceOrView == NULL)
        Ps4SetError(
            (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
            E_INVALIDARG);
}

static VOID APIENTRY
Ps4AssignDebugBinary11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HSHADER Shader,
    UINT BinarySize,
    const VOID *Binary)
{
    (VOID)hDevice;
    (VOID)Shader;
    (VOID)Binary;
    if (BinarySize != 0 && Binary == NULL)
        Ps4SetError(
            (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate,
            E_INVALIDARG);
}

static VOID APIENTRY
Ps4CheckDirectFlipSupport11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_HRESOURCE ApplicationResource,
    D3D10DDI_HRESOURCE DwmResource,
    UINT CheckFlags,
    BOOL *Supported)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    PS4_D3D11_RESOURCE *Application =
        (PS4_D3D11_RESOURCE *)
            ApplicationResource.pDrvPrivate;
    PS4_D3D11_RESOURCE *Dwm =
        (PS4_D3D11_RESOURCE *)DwmResource.pDrvPrivate;

    if (Supported == NULL)
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }
    *Supported =
        CheckFlags == 0 &&
        Application != NULL && Dwm != NULL &&
        Application->IsPrimary &&
        Dwm->IsPrimary &&
        Application->HasSoftGpuPrivate &&
        Dwm->HasSoftGpuPrivate &&
        Application->hAllocation != 0 &&
        Dwm->hAllocation != 0 &&
        Ps4IsBgraOrBgrxFormat(
            Application->DxgiFormat, NULL) &&
        Application->DxgiFormat == Dwm->DxgiFormat &&
        Application->MsaaSamples == 0 &&
        Dwm->MsaaSamples == 0 &&
        Application->SubresourceCount == 1 &&
        Dwm->SubresourceCount == 1 &&
        Application->Subresources[0].Width ==
            Dwm->Subresources[0].Width &&
        Application->Subresources[0].Height ==
            Dwm->Subresources[0].Height &&
        Application->Subresources[0].RowPitch ==
            Dwm->Subresources[0].RowPitch;
}

static VOID APIENTRY
Ps4ClearView11_1(
    D3D10DDI_HDEVICE hDevice,
    D3D11DDI_HANDLETYPE ViewType,
    VOID *View,
    const FLOAT Color[4],
    const D3D10_DDI_RECT *Rects,
    UINT NumRects)
{
    PS4_D3D11_DEVICE *Dev =
        (PS4_D3D11_DEVICE *)hDevice.pDrvPrivate;
    D3D10_DDI_RECT FullRect = {0};
    const D3D10_DDI_RECT *ClearRects = Rects;
    UINT i, ClearCount = NumRects;

    if (Dev == NULL || View == NULL || Color == NULL ||
        (NumRects != 0 && Rects == NULL))
    {
        Ps4SetError(Dev, E_INVALIDARG);
        return;
    }

    switch (ViewType)
    {
        case D3D10DDI_HT_RENDERTARGETVIEW:
        {
            PS4_D3D11_RTV *Rtv =
                (PS4_D3D11_RTV *)View;
            if (Rtv->Resource == NULL ||
                Rtv->Dimension ==
                    D3D10DDIRESOURCE_TEXTURE3D ||
                Rtv->Subresource >=
                    Rtv->Resource->SubresourceCount)
            {
                Ps4SetError(Dev, E_INVALIDARG);
                return;
            }
            if (NumRects == 0)
            {
                const PS4_D3D11_SUBRESOURCE *Sub =
                    &Rtv->Resource->Subresources[
                        Rtv->Subresource];
                FullRect.right = (LONG)Sub->Width;
                FullRect.bottom = (LONG)Sub->Height;
                ClearRects = &FullRect;
                ClearCount = 1;
            }
            for (i = 0; i < ClearCount; ++i)
                if (!Ps4ClearRenderTargetRect(
                        Dev, Rtv, &ClearRects[i], Color))
                    return;
            break;
        }
        case D3D10DDI_HT_DEPTHSTENCILVIEW:
        {
            PS4_D3D11_DSV *Dsv =
                (PS4_D3D11_DSV *)View;
            ULONG Format;
            if (Dsv->Resource == NULL ||
                Dsv->Dimension ==
                    D3D10DDIRESOURCE_TEXTURE3D ||
                Dsv->Subresource >=
                    Dsv->Resource->SubresourceCount)
            {
                Ps4SetError(Dev, E_INVALIDARG);
                return;
            }
            Format = Dsv->Ps4Format !=
                PS4_3D_FMT_UNKNOWN ?
                Dsv->Ps4Format :
                Dsv->Resource->Ps4Format;
            if (Ps4WddmDsvHasStencil(Format))
            {
                Ps4SetError(Dev, E_NOTIMPL);
                return;
            }
            if (NumRects == 0)
            {
                const PS4_D3D11_SUBRESOURCE *Sub =
                    &Dsv->Resource->Subresources[
                        Dsv->Subresource];
                FullRect.right = (LONG)Sub->Width;
                FullRect.bottom = (LONG)Sub->Height;
                ClearRects = &FullRect;
                ClearCount = 1;
            }
            for (i = 0; i < ClearCount; ++i)
                if (!Ps4ClearDepthStencilRect(
                        Dev, Dsv,
                        D3D10_DDI_CLEAR_DEPTH,
                        Color[0], 0, &ClearRects[i]))
                    return;
            break;
        }
        case D3D11DDI_HT_UNORDEREDACCESSVIEW:
        {
            PS4_D3D11_UAV *Uav =
                (PS4_D3D11_UAV *)View;
            if (Uav->Resource == NULL ||
                Uav->Dimension ==
                    D3D10DDIRESOURCE_TEXTURE3D)
            {
                Ps4SetError(Dev, E_INVALIDARG);
                return;
            }
            if (NumRects == 0)
            {
                if (Uav->IsBuffer)
                {
                    FullRect.right =
                        (LONG)Uav->NumElements;
                    FullRect.bottom = 1;
                }
                else
                {
                    const PS4_D3D11_SUBRESOURCE *Sub;
                    if (Uav->Subresource >=
                        Uav->Resource->SubresourceCount)
                    {
                        Ps4SetError(
                            Dev, E_INVALIDARG);
                        return;
                    }
                    Sub = &Uav->Resource->Subresources[
                        Uav->Subresource];
                    FullRect.right =
                        (LONG)Sub->Width;
                    FullRect.bottom =
                        (LONG)Sub->Height;
                }
                ClearRects = &FullRect;
                ClearCount = 1;
            }
            for (i = 0; i < ClearCount; ++i)
                if (!Ps4ClearUnorderedAccessViewRect(
                        Dev, Uav,
                        &ClearRects[i], Color))
                    return;
            break;
        }
        default:
            Ps4SetError(Dev, E_NOTIMPL);
            break;
    }
}

static VOID
Ps4PopulateDeviceFuncs11_1(D3D11_1DDI_DEVICEFUNCS *Functions)
{
    D3D11DDI_DEVICEFUNCS Base;

    Ps4PopulateDeviceFuncs(&Base);
    C_ASSERT(sizeof(Base) <= sizeof(*Functions));
    ZeroMemory(Functions, sizeof(*Functions));
    RtlCopyMemory(Functions, &Base, sizeof(Base));

    Functions->pfnVsSetConstantBuffers =
        Ps4VsSetConstantBuffers11_1;
    Functions->pfnPsSetConstantBuffers =
        Ps4PsSetConstantBuffers11_1;
    Functions->pfnGsSetConstantBuffers =
        Ps4GsSetConstantBuffers11_1;
    Functions->pfnHsSetConstantBuffers =
        Ps4HsSetConstantBuffers11_1;
    Functions->pfnDsSetConstantBuffers =
        Ps4DsSetConstantBuffers11_1;
    Functions->pfnCsSetConstantBuffers =
        Ps4CsSetConstantBuffers11_1;
    Functions->pfnResourceCopyRegion =
        Ps4ResourceCopyRegion11_1;
    Functions->pfnDefaultConstantBufferUpdateSubresourceUP =
        Ps4ResourceUpdateSubresourceUP11_1;
    Functions->pfnResourceUpdateSubresourceUP =
        Ps4ResourceUpdateSubresourceUP11_1;
    Functions->pfnResourceConvertRegion =
        Ps4ResourceConvertRegion11_1;
    Functions->pfnFlush = Ps4Flush11_1;
    Functions->pfnRelocateDeviceFuncs =
        Ps4RelocateDeviceFuncs11_1;
    Functions->pfnCalcPrivateBlendStateSize =
        Ps4CalcPrivateBlendStateSize11_1;
    Functions->pfnCreateBlendState =
        Ps4CreateBlendState11_1;
    Functions->pfnCalcPrivateRasterizerStateSize =
        Ps4CalcPrivateRasterizerStateSize11_1;
    Functions->pfnCreateRasterizerState =
        Ps4CreateRasterizerState11_1;
    Functions->pfnCalcPrivateShaderSize =
        Ps4CalcPrivateShaderSize11_1;
    Functions->pfnCreateVertexShader =
        Ps4CreateVertexShader11_1;
    Functions->pfnCreateGeometryShader =
        Ps4CreateGeometryShader11_1;
    Functions->pfnCreatePixelShader =
        Ps4CreatePixelShader11_1;
    Functions->pfnCalcPrivateGeometryShaderWithStreamOutput =
        Ps4CalcPrivateGeometryShaderWithStreamOutput11_1;
    Functions->pfnCreateGeometryShaderWithStreamOutput =
        Ps4CreateGeometryShaderWithStreamOutput11_1;
    Functions->pfnCreateHullShader =
        Ps4CreateHullShader11_1;
    Functions->pfnCreateDomainShader =
        Ps4CreateDomainShader11_1;
    Functions->pfnCalcPrivateTessellationShaderSize =
        Ps4CalcPrivateTessellationShaderSize11_1;
    Functions->pfnDiscard = Ps4Discard11_1;
    Functions->pfnAssignDebugBinary =
        Ps4AssignDebugBinary11_1;
    Functions->pfnDynamicConstantBufferMapNoOverwrite =
        Ps4ResourceMap;
    Functions->pfnCheckDirectFlipSupport =
        Ps4CheckDirectFlipSupport11_1;
    Functions->pfnClearView = Ps4ClearView11_1;
}

static VOID
Ps4InitDefaultDeviceStates(PS4_D3D11_DEVICE *Dev)
{
    for (UINT i = 0; i < PS4_D3D11_MAX_RTVS; ++i)
    {
        PS4_D3D11_BLEND_TARGET *Target = &Dev->DefaultBlendState.Targets[i];
        Target->BlendEnable = FALSE;
        Target->Blend.SrcBlend = PS4_3D_BLEND_ONE;
        Target->Blend.DestBlend = PS4_3D_BLEND_ZERO;
        Target->Blend.BlendOp = PS4_3D_BLEND_OP_ADD;
        Target->Blend.SrcBlendAlpha = PS4_3D_BLEND_ONE;
        Target->Blend.DestBlendAlpha = PS4_3D_BLEND_ZERO;
        Target->Blend.BlendOpAlpha = PS4_3D_BLEND_OP_ADD;
        Target->ColorWriteMask = 0x0FU;
    }
    Dev->BlendFactor[0] = 1.0f;
    Dev->BlendFactor[1] = 1.0f;
    Dev->BlendFactor[2] = 1.0f;
    Dev->BlendFactor[3] = 1.0f;
    Dev->SampleMask = 0xFFFFFFFFU;

    Dev->DefaultDepthStencilState.DepthEnable = TRUE;
    Dev->DefaultDepthStencilState.DepthWrite = TRUE;
    Dev->DefaultDepthStencilState.DepthFunc = PS4_3D_CMP_LESS;
    Dev->DefaultDepthStencilState.StencilEnable = FALSE;
    Dev->DefaultDepthStencilState.StencilReadMask = 0xFFU;
    Dev->DefaultDepthStencilState.StencilWriteMask = 0xFFU;
    Dev->DefaultDepthStencilState.FrontStencil.Func = PS4_3D_CMP_ALWAYS;
    Dev->DefaultDepthStencilState.FrontStencil.FailOp = PS4_3D_STENCIL_OP_KEEP;
    Dev->DefaultDepthStencilState.FrontStencil.DepthFailOp = PS4_3D_STENCIL_OP_KEEP;
    Dev->DefaultDepthStencilState.FrontStencil.PassOp = PS4_3D_STENCIL_OP_KEEP;
    Dev->DefaultDepthStencilState.BackStencil = Dev->DefaultDepthStencilState.FrontStencil;

    Dev->DefaultRasterizerState.Wireframe = FALSE;
    Dev->DefaultRasterizerState.CullMode = PS4_3D_CULL_BACK;
    Dev->DefaultRasterizerState.FrontCounterClockwise = FALSE;
    Dev->DefaultRasterizerState.DepthClipEnable = TRUE;
    Dev->DefaultRasterizerState.ScissorEnable = FALSE;

    ZeroMemory(&Dev->DefaultSamplerState, sizeof(Dev->DefaultSamplerState));
    Dev->DefaultSamplerState.Desc.Flags =
        PS4_3D_SAMP_FILTER_LINEAR_MIN |
        PS4_3D_SAMP_FILTER_LINEAR_MAG |
        PS4_3D_SAMP_FILTER_LINEAR_MIP;
    Dev->DefaultSamplerState.Desc.AddressU = PS4_3D_ADDR_CLAMP;
    Dev->DefaultSamplerState.Desc.AddressV = PS4_3D_ADDR_CLAMP;
    Dev->DefaultSamplerState.Desc.AddressW = PS4_3D_ADDR_CLAMP;
    Dev->DefaultSamplerState.Desc.MaxLod = 3.402823466e+38F;
    Dev->DefaultSamplerState.Desc.ComparisonFunc = PS4_3D_CMP_NEVER;

    Dev->Topology = D3D10_DDI_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

/* ============================================================================
 * Direct3D 10.0 DDI Wrappers & Dispatch Table
 * ============================================================================ */

static VOID APIENTRY
Ps4SetRenderTargets10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDI_HRENDERTARGETVIEW *phRTVs,
    UINT NumRTVs,
    UINT ClearSlots,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV)
{
    Ps4SetRenderTargets(hDevice, phRTVs, NumRTVs, ClearSlots, hDSV,
                        NULL, NULL, 0, 0, 0, 0);
}

static VOID APIENTRY
Ps4RelocateDeviceFuncs10(
    D3D10DDI_HDEVICE hDevice,
    D3D10DDI_DEVICEFUNCS *pDeviceFuncs)
{
    (VOID)hDevice;
    (VOID)pDeviceFuncs;
}

static SIZE_T APIENTRY
Ps4CalcPrivateResourceSize10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATERESOURCE *pCreateResource)
{
    (VOID)hDevice;
    (VOID)pCreateResource;
    return sizeof(PS4_D3D11_RESOURCE);
}

static VOID APIENTRY
Ps4CreateResource10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATERESOURCE *pCreateResource,
    D3D10DDI_HRESOURCE hResource,
    D3D10DDI_HRTRESOURCE hRTResource)
{
    D3D11DDIARG_CREATERESOURCE Create11;

    if (pCreateResource == NULL)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_INVALIDARG);
        return;
    }

    ZeroMemory(&Create11, sizeof(Create11));
    Create11.pMipInfoList = pCreateResource->pMipInfoList;
    Create11.pInitialDataUP = pCreateResource->pInitialDataUP;
    Create11.ResourceDimension = pCreateResource->ResourceDimension;
    Create11.Usage = pCreateResource->Usage;
    Create11.BindFlags = pCreateResource->BindFlags;
    Create11.MapFlags = pCreateResource->MapFlags;
    Create11.MiscFlags = pCreateResource->MiscFlags;
    Create11.Format = pCreateResource->Format;
    Create11.SampleDesc = pCreateResource->SampleDesc;
    Create11.MipLevels = pCreateResource->MipLevels;
    Create11.ArraySize = pCreateResource->ArraySize;
    Create11.pPrimaryDesc = pCreateResource->pPrimaryDesc;
    Ps4CreateResource(hDevice, &Create11, hResource, hRTResource);
}

static SIZE_T APIENTRY
Ps4CalcPrivateShaderResourceViewSize10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATESHADERRESOURCEVIEW *pCreateSRV)
{
    (VOID)hDevice;
    (VOID)pCreateSRV;
    return sizeof(PS4_D3D11_SRV);
}

static VOID APIENTRY
Ps4CreateShaderResourceView10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATESHADERRESOURCEVIEW *pCreateSRV,
    D3D10DDI_HSHADERRESOURCEVIEW hSRV,
    D3D10DDI_HRTSHADERRESOURCEVIEW hRTSRV)
{
    D3D11DDIARG_CREATESHADERRESOURCEVIEW Srv11;

    if (pCreateSRV == NULL)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_INVALIDARG);
        return;
    }

    ZeroMemory(&Srv11, sizeof(Srv11));
    Srv11.hDrvResource = pCreateSRV->hDrvResource;
    Srv11.Format = pCreateSRV->Format;
    Srv11.ResourceDimension = pCreateSRV->ResourceDimension;
    switch (pCreateSRV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_BUFFER:
            Srv11.Buffer = pCreateSRV->Buffer;
            break;
        case D3D10DDIRESOURCE_TEXTURE1D:
            Srv11.Tex1D = pCreateSRV->Tex1D;
            break;
        case D3D10DDIRESOURCE_TEXTURE2D:
            Srv11.Tex2D = pCreateSRV->Tex2D;
            break;
        case D3D10DDIRESOURCE_TEXTURE3D:
            Srv11.Tex3D = pCreateSRV->Tex3D;
            break;
        case D3D10DDIRESOURCE_TEXTURECUBE:
            Srv11.TexCube.MostDetailedMip = pCreateSRV->TexCube.MostDetailedMip;
            Srv11.TexCube.MipLevels = pCreateSRV->TexCube.MipLevels;
            Srv11.TexCube.First2DArrayFace = 0;
            Srv11.TexCube.NumCubes = 1;
            break;
        default:
            break;
    }
    Ps4CreateShaderResourceView(hDevice, &Srv11, hSRV, hRTSRV);
}

static SIZE_T APIENTRY
Ps4CalcPrivateDepthStencilViewSize10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *pCreateDSV)
{
    (VOID)hDevice;
    (VOID)pCreateDSV;
    return sizeof(PS4_D3D11_DSV);
}

static VOID APIENTRY
Ps4CreateDepthStencilView10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEDEPTHSTENCILVIEW *pCreateDSV,
    D3D10DDI_HDEPTHSTENCILVIEW hDSV,
    D3D10DDI_HRTDEPTHSTENCILVIEW hRTDSV)
{
    D3D11DDIARG_CREATEDEPTHSTENCILVIEW Dsv11;

    if (pCreateDSV == NULL)
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_INVALIDARG);
        return;
    }

    ZeroMemory(&Dsv11, sizeof(Dsv11));
    Dsv11.hDrvResource = pCreateDSV->hDrvResource;
    Dsv11.Format = pCreateDSV->Format;
    Dsv11.ResourceDimension = pCreateDSV->ResourceDimension;
    Dsv11.Flags = 0;
    switch (pCreateDSV->ResourceDimension)
    {
        case D3D10DDIRESOURCE_TEXTURE1D:
            Dsv11.Tex1D = pCreateDSV->Tex1D;
            break;
        case D3D10DDIRESOURCE_TEXTURE2D:
            Dsv11.Tex2D = pCreateDSV->Tex2D;
            break;
        case D3D10DDIRESOURCE_TEXTURECUBE:
            Dsv11.TexCube = pCreateDSV->TexCube;
            break;
        default:
            break;
    }
    Ps4CreateDepthStencilView(hDevice, &Dsv11, hDSV, hRTDSV);
}

static SIZE_T APIENTRY
Ps4CalcPrivateBlendStateSize10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_BLEND_DESC *pBlendDesc)
{
    (VOID)hDevice;
    (VOID)pBlendDesc;
    return sizeof(PS4_D3D11_BLEND_STATE);
}

static VOID APIENTRY
Ps4CreateBlendState10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10_DDI_BLEND_DESC *pBlendDesc,
    D3D10DDI_HBLENDSTATE hBlendState,
    D3D10DDI_HRTBLENDSTATE hRTBlendState)
{
    D3D10_1_DDI_BLEND_DESC Desc10_1;
    UINT i;

    if (pBlendDesc == NULL)
        return;

    ZeroMemory(&Desc10_1, sizeof(Desc10_1));
    Desc10_1.AlphaToCoverageEnable = pBlendDesc->AlphaToCoverageEnable;
    /* D3D10 shares factors and ops, but not blend enable or write masks. */
    Desc10_1.IndependentBlendEnable = TRUE;
    for (i = 0; i < D3D10_DDI_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i)
    {
        Desc10_1.RenderTarget[i].BlendEnable = pBlendDesc->BlendEnable[i];
        Desc10_1.RenderTarget[i].SrcBlend = pBlendDesc->SrcBlend;
        Desc10_1.RenderTarget[i].DestBlend = pBlendDesc->DestBlend;
        Desc10_1.RenderTarget[i].BlendOp = pBlendDesc->BlendOp;
        Desc10_1.RenderTarget[i].SrcBlendAlpha = pBlendDesc->SrcBlendAlpha;
        Desc10_1.RenderTarget[i].DestBlendAlpha = pBlendDesc->DestBlendAlpha;
        Desc10_1.RenderTarget[i].BlendOpAlpha = pBlendDesc->BlendOpAlpha;
        Desc10_1.RenderTarget[i].RenderTargetWriteMask = pBlendDesc->RenderTargetWriteMask[i];
    }
    Ps4CreateBlendState(hDevice, &Desc10_1, hBlendState, hRTBlendState);
}

static SIZE_T APIENTRY
Ps4CalcPrivateGeometryShaderWithStreamOutput10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pCreate,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    (VOID)hDevice;
    (VOID)pCreate;
    (VOID)pSignatures;
    return sizeof(PS4_D3D11_SHADER);
}

static VOID APIENTRY
Ps4CreateGeometryShaderWithStreamOutput10(
    D3D10DDI_HDEVICE hDevice,
    const D3D10DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT *pCreate,
    D3D10DDI_HSHADER hShader,
    D3D10DDI_HRTSHADER hRTShader,
    const D3D10DDIARG_STAGE_IO_SIGNATURES *pSignatures)
{
    D3D11DDIARG_STREAM_OUTPUT_DECLARATION_ENTRY Entries[PS4_GCN_SO_STREAM_DWORDS];
    D3D11DDIARG_CREATEGEOMETRYSHADERWITHSTREAMOUTPUT Create;
    UINT Strides[PS4_GCN_SO_SLOTS] = {0}, Mask, i;
    BOOL SeveralSlots = FALSE;

    if (pCreate == NULL || (pCreate->NumEntries != 0 && pCreate->pOutputStreamDecl == NULL) ||
        pCreate->NumEntries > ARRAYSIZE(Entries))
    {
        Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_INVALIDARG);
        return;
    }
    ZeroMemory(&Create, sizeof(Create));
    for (i = 0; i < pCreate->NumEntries; ++i)
    {
        if (pCreate->pOutputStreamDecl[i].OutputSlot >= ARRAYSIZE(Strides))
        {
            Ps4SetError((PS4_D3D11_DEVICE *)hDevice.pDrvPrivate, E_INVALIDARG);
            return;
        }
        SeveralSlots |= pCreate->pOutputStreamDecl[i].OutputSlot != 0;
        for (Mask = pCreate->pOutputStreamDecl[i].RegisterMask; Mask != 0; Mask &= Mask - 1U)
            Strides[pCreate->pOutputStreamDecl[i].OutputSlot] += sizeof(ULONG);
        Entries[i].Stream = 0;
        Entries[i].OutputSlot = pCreate->pOutputStreamDecl[i].OutputSlot;
        Entries[i].RegisterIndex = pCreate->pOutputStreamDecl[i].RegisterIndex;
        Entries[i].RegisterMask = pCreate->pOutputStreamDecl[i].RegisterMask;
    }
    Create.pShaderCode = pCreate->pShaderCode;
    Create.pOutputStreamDecl = Entries;
    Create.NumEntries = pCreate->NumEntries;
    /* D3D10 has a stride for a declaration of slot 0 only. The vertices of several buffers
     * follow each other without space between them. */
    if (!SeveralSlots && pCreate->StreamOutputStrideInBytes != 0)
        Strides[0] = pCreate->StreamOutputStrideInBytes;
    Create.BufferStridesInBytes = Strides;
    Create.NumStrides = ARRAYSIZE(Strides);
    Create.RasterizedStream = 0;
    Ps4CreateGeometryShaderWithStreamOutput(hDevice, &Create, hShader, hRTShader, pSignatures);
}

static VOID
Ps4PopulateDeviceFuncs10(D3D10DDI_DEVICEFUNCS *f)
{
    ZeroMemory(f, sizeof(*f));

    f->pfnDefaultConstantBufferUpdateSubresourceUP = Ps4ResourceUpdateSubresourceUP;
    f->pfnVsSetConstantBuffers = Ps4VsSetConstantBuffers;
    f->pfnPsSetShaderResources = Ps4PsSetShaderResources;
    f->pfnPsSetShader = Ps4PsSetShader;
    f->pfnPsSetSamplers = Ps4PsSetSamplers;
    f->pfnVsSetShader = Ps4VsSetShader;
    f->pfnDrawIndexed = Ps4DrawIndexed;
    f->pfnDraw = Ps4Draw;
    f->pfnDynamicIABufferMapNoOverwrite = Ps4ResourceMap;
    f->pfnDynamicIABufferUnmap = Ps4ResourceUnmap;
    f->pfnDynamicConstantBufferMapDiscard = Ps4ResourceMap;
    f->pfnDynamicIABufferMapDiscard = Ps4ResourceMap;
    f->pfnDynamicConstantBufferUnmap = Ps4ResourceUnmap;
    f->pfnPsSetConstantBuffers = Ps4PsSetConstantBuffers;
    f->pfnIaSetInputLayout = Ps4IaSetInputLayout;
    f->pfnIaSetVertexBuffers = Ps4IaSetVertexBuffers;
    f->pfnIaSetIndexBuffer = Ps4IaSetIndexBuffer;
    f->pfnDrawIndexedInstanced = Ps4DrawIndexedInstanced;
    f->pfnDrawInstanced = Ps4DrawInstanced;
    f->pfnDynamicResourceMapDiscard = Ps4ResourceMap;
    f->pfnDynamicResourceUnmap = Ps4ResourceUnmap;
    f->pfnGsSetConstantBuffers = Ps4GsSetConstantBuffers;
    f->pfnGsSetShader = Ps4GsSetShader;
    f->pfnIaSetTopology = Ps4IaSetTopology;
    f->pfnStagingResourceMap = Ps4ResourceMap;
    f->pfnStagingResourceUnmap = Ps4ResourceUnmap;
    f->pfnVsSetShaderResources = Ps4VsSetShaderResources;
    f->pfnVsSetSamplers = Ps4VsSetSamplers;
    f->pfnGsSetShaderResources = Ps4GsSetShaderResources;
    f->pfnGsSetSamplers = Ps4GsSetSamplers;
    f->pfnSetRenderTargets = Ps4SetRenderTargets10;
    f->pfnShaderResourceViewReadAfterWriteHazard = Ps4ShaderResourceViewReadAfterWriteHazard;
    f->pfnResourceReadAfterWriteHazard = Ps4ResourceReadAfterWriteHazard;
    f->pfnSetBlendState = Ps4SetBlendState;
    f->pfnSetDepthStencilState = Ps4SetDepthStencilState;
    f->pfnSetRasterizerState = Ps4SetRasterizerState;
    f->pfnQueryEnd = Ps4QueryEnd;
    f->pfnQueryBegin = Ps4QueryBegin;
    f->pfnResourceCopyRegion = Ps4ResourceCopyRegion;
    f->pfnResourceUpdateSubresourceUP = Ps4ResourceUpdateSubresourceUP;
    f->pfnSoSetTargets = Ps4SoSetTargets;
    f->pfnDrawAuto = Ps4DrawAuto;
    f->pfnSetViewports = Ps4SetViewports;
    f->pfnSetScissorRects = Ps4SetScissorRects;
    f->pfnClearRenderTargetView = Ps4ClearRenderTargetView;
    f->pfnClearDepthStencilView = Ps4ClearDepthStencilView;
    f->pfnSetPredication = Ps4SetPredication;
    f->pfnQueryGetData = Ps4QueryGetData;
    f->pfnFlush = Ps4Flush;
    f->pfnGenMips = Ps4GenMips;
    f->pfnResourceCopy = Ps4ResourceCopy;
    f->pfnResourceResolveSubresource = Ps4ResourceResolveSubresource;
    f->pfnResourceMap = Ps4ResourceMap;
    f->pfnResourceUnmap = Ps4ResourceUnmap;
    f->pfnResourceIsStagingBusy = Ps4ResourceIsStagingBusy;
    f->pfnRelocateDeviceFuncs = Ps4RelocateDeviceFuncs10;
    f->pfnCalcPrivateResourceSize = Ps4CalcPrivateResourceSize10;
    f->pfnCalcPrivateOpenedResourceSize = Ps4CalcPrivateOpenedResourceSize;
    f->pfnCreateResource = Ps4CreateResource10;
    f->pfnOpenResource = Ps4OpenResource;
    f->pfnDestroyResource = Ps4DestroyResource;
    f->pfnCalcPrivateShaderResourceViewSize = Ps4CalcPrivateShaderResourceViewSize10;
    f->pfnCreateShaderResourceView = Ps4CreateShaderResourceView10;
    f->pfnDestroyShaderResourceView = Ps4DestroyShaderResourceView;
    f->pfnCalcPrivateRenderTargetViewSize = Ps4CalcPrivateRenderTargetViewSize;
    f->pfnCreateRenderTargetView = Ps4CreateRenderTargetView;
    f->pfnDestroyRenderTargetView = Ps4DestroyRenderTargetView;
    f->pfnCalcPrivateDepthStencilViewSize = Ps4CalcPrivateDepthStencilViewSize10;
    f->pfnCreateDepthStencilView = Ps4CreateDepthStencilView10;
    f->pfnDestroyDepthStencilView = Ps4DestroyDepthStencilView;
    f->pfnCalcPrivateElementLayoutSize = Ps4CalcPrivateElementLayoutSize;
    f->pfnCreateElementLayout = Ps4CreateElementLayout;
    f->pfnDestroyElementLayout = Ps4DestroyElementLayout;
    f->pfnCalcPrivateBlendStateSize = Ps4CalcPrivateBlendStateSize10;
    f->pfnCreateBlendState = Ps4CreateBlendState10;
    f->pfnDestroyBlendState = Ps4DestroyBlendState;
    f->pfnCalcPrivateDepthStencilStateSize = Ps4CalcPrivateDepthStencilStateSize;
    f->pfnCreateDepthStencilState = Ps4CreateDepthStencilState;
    f->pfnDestroyDepthStencilState = Ps4DestroyDepthStencilState;
    f->pfnCalcPrivateRasterizerStateSize = Ps4CalcPrivateRasterizerStateSize;
    f->pfnCreateRasterizerState = Ps4CreateRasterizerState;
    f->pfnDestroyRasterizerState = Ps4DestroyRasterizerState;
    f->pfnCalcPrivateShaderSize = Ps4CalcPrivateShaderSize;
    f->pfnCreateVertexShader = Ps4CreateVertexShader;
    f->pfnCreateGeometryShader = Ps4CreateGeometryShader;
    f->pfnCreatePixelShader = Ps4CreatePixelShader;
    f->pfnCalcPrivateGeometryShaderWithStreamOutput = Ps4CalcPrivateGeometryShaderWithStreamOutput10;
    f->pfnCreateGeometryShaderWithStreamOutput = Ps4CreateGeometryShaderWithStreamOutput10;
    f->pfnDestroyShader = Ps4DestroyShader;
    f->pfnCalcPrivateSamplerSize = Ps4CalcPrivateSamplerSize;
    f->pfnCreateSampler = Ps4CreateSampler;
    f->pfnDestroySampler = Ps4DestroySampler;
    f->pfnCalcPrivateQuerySize = Ps4CalcPrivateQuerySize;
    f->pfnCreateQuery = Ps4CreateQuery;
    f->pfnDestroyQuery = Ps4DestroyQuery;
    f->pfnCheckFormatSupport = Ps4CheckFormatSupport;
    f->pfnCheckMultisampleQualityLevels = Ps4CheckMultisampleQualityLevels;
    f->pfnCheckCounterInfo = Ps4CheckCounterInfo;
    f->pfnCheckCounter = Ps4CheckCounter;
    f->pfnDestroyDevice = Ps4DestroyDevice;
    f->pfnSetTextFilterSize = Ps4NoopSetTextFilterSize;
}

/* ============================================================================
 * Adapter DDI Functions & OpenAdapter10 / OpenAdapter10_2 Exports
 * ============================================================================ */

static SIZE_T APIENTRY
Ps4CalcPrivateDeviceSize(
    D3D10DDI_HADAPTER hAdapter,
    const D3D10DDIARG_CALCPRIVATEDEVICESIZE *pData)
{
    (VOID)hAdapter;
    (VOID)pData;
    return sizeof(PS4_D3D11_DEVICE);
}

#define PS4_D3D11_REQUIRED_CAPS \
    (PS4GPU_CAP_SDMA0 | PS4GPU_CAP_GFX7_RING | PS4GPU_CAP_GFX3D_PIPELINE)

/* A REG_DWORD of the parameters of ps4gpu, or Default if there is none. */
static DWORD
Ps4ReadParameter(const CHAR *Name, DWORD Default)
{
    DWORD Value = 0, Size = sizeof(Value);

    return RegGetValueA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\ps4gpu\\Parameters",
                        Name, RRF_RT_REG_DWORD, NULL, &Value, &Size) == ERROR_SUCCESS ? Value : Default;
}

static HRESULT APIENTRY
Ps4CreateDevice(
    D3D10DDI_HADAPTER hAdapter,
    D3D10DDIARG_CREATEDEVICE *pCreateData)
{
    PS4_D3D11_ADAPTER *Adapter = (PS4_D3D11_ADAPTER *)hAdapter.pDrvPrivate;
    PS4_D3D11_DEVICE *Dev;
    D3DDDICB_CREATECONTEXT Ctx;
    ULONG LargeBatch = SOFTGPU_CONTEXT_LARGE_BATCH_MAGIC;
    BOOL IsD3D10;
    BOOL IsD3D11_1;
    ULONG Caps = 0;
    HRESULT Hr;

    if (Adapter == NULL || pCreateData == NULL ||
        pCreateData->hDrvDevice.pDrvPrivate == NULL ||
        pCreateData->pKTCallbacks == NULL)
    {
        return E_INVALIDARG;
    }

    IsD3D10 = (pCreateData->Interface < D3D11_0_DDI_INTERFACE_VERSION);
    IsD3D11_1 =
        (pCreateData->Interface == D3D11_1_DDI_INTERFACE_VERSION);
    if (IsD3D10 ? (pCreateData->pDeviceFuncs == NULL) :
        (IsD3D11_1 ?
            (pCreateData->p11_1DeviceFuncs == NULL) :
            (pCreateData->p11DeviceFuncs == NULL)))
        return E_INVALIDARG;

    Dev = (PS4_D3D11_DEVICE *)pCreateData->hDrvDevice.pDrvPrivate;
    ZeroMemory(Dev, sizeof(*Dev));

    Dev->Adapter = Adapter;
    Dev->hRTDevice = pCreateData->hRTDevice;
    Dev->hRTCoreLayer = pCreateData->hRTCoreLayer;
    Dev->Interface = pCreateData->Interface;
    Dev->Version = pCreateData->Version;
    Dev->Flags = pCreateData->Flags;
    Dev->Limits = Ps4D3d11ResourceLimits(!IsD3D10 &&
        (pCreateData->Flags & (D3D11DDI_CREATEDEVICE_FLAG_3DPIPELINESUPPORT_MASK |
                               D3D11DDI_CREATEDEVICE_FLAG_3DPIPELINESUPPORT_MASK2)) ==
        (D3D11DDI_3DPIPELINELEVEL_11_0 << D3D11DDI_CREATEDEVICE_FLAG_3DPIPELINESUPPORT_SHIFT));
    Dev->KTCallbacks = *pCreateData->pKTCallbacks;
    if (Dev->KTCallbacks.pfnEscapeCb != NULL)
    {
        PS4GPU_ESCAPE_QUERY_INFO Info = {0};
        D3DDDICB_ESCAPE Escape = {0};

        Info.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        Info.Header.Op = PS4GPU_ESCAPE_OP_QUERY_INFO;
        Info.Header.Size = sizeof(Info);
        Info.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        Escape.hDevice = Dev->hRTDevice.handle;
        Escape.pPrivateDriverData = &Info;
        Escape.PrivateDriverDataSize = sizeof(Info);
        if (SUCCEEDED(Dev->KTCallbacks.pfnEscapeCb(Adapter->hRTAdapter.handle, &Escape)) &&
            Info.Header.Status == 0)
        {
            const ULONG MsaaCaps = PS4GPU_INFO_MSAA_RGBA8 | PS4GPU_INFO_MSAA_RGBA8_COPY | PS4GPU_INFO_MSAA_RGBA8_LOAD;
            WCHAR Enable[2];
            const BOOL ExperimentalMsaa = GetEnvironmentVariableW(L"PS4_D3D11_MSAA",
                Enable, ARRAYSIZE(Enable)) == 1U && Enable[0] == L'1';

            Caps = Info.Caps;
            Dev->HasUvdDecode = !IsD3D10 && (Info.Caps & PS4GPU_CAP_UVD_H264) != 0;
            Dev->HasHardwarePipelineStats = (Info.Caps & PS4GPU_CAP_GFX3D_PIPELINE_STATS) != 0;
            Dev->HasExperimentalQuerySamples = GetEnvironmentVariableW(L"PS4_D3D11_QUERY_SAMPLES",
                Enable, ARRAYSIZE(Enable)) == 1U && Enable[0] == L'1';
            Dev->HasHardwareCompute = (Info.Caps & PS4GPU_CAP_COMPUTE_TEST_OK) != 0;
            Dev->HasPrivateVsSrvs = (Info.Header.Reserved & PS4GPU_INFO_PRIVATE_VS_SRVS) != 0;
            Dev->HasExperimentalSrvExt =
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_EXPERIMENTAL_SRV_EXT) != 0;
            Dev->HasShaderScratch = (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_SHADER_SCRATCH) != 0;
            Dev->HasDepthPlanes = (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_DEPTH_PLANES) != 0;
            Dev->HasDepthMips = (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_DEPTH_MIPS) != 0;
            Dev->HasHtile = (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_HTILE) != 0;
            Dev->HasTextureFormats = (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_TEXTURE_FORMATS) != 0;
            Dev->HasExperimentalPsUavs = !IsD3D10 &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_PS_UAVS) != 0;
            Dev->HasPrivateSo =
                (Info.Header.Reserved & PS4GPU_INFO_PRIVATE_SO_SLOT0) != 0;
            Dev->HasPrivateSoSlots = Dev->HasPrivateSo &&
                (Info.Header.Reserved & PS4GPU_INFO_PRIVATE_SO_SLOTS) != 0;
            Dev->HasPrivatePointGs =
                (Info.Header.Reserved & PS4GPU_INFO_PRIVATE_POINT_GS) != 0;
            Dev->HasPrivateGeometryGs =
                (Info.Header.Reserved & PS4GPU_INFO_PRIVATE_GEOMETRY_GS) != 0;
            Dev->HasPrivateGsSo = Dev->HasPrivateSoSlots && Dev->HasPrivateGeometryGs &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_GS_SO) != 0;
            Dev->HasSoStats = Dev->HasPrivateGsSo &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_SO_STATS) != 0;
            Dev->HasPrivateDrawAuto = Dev->HasPrivateSo &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_DRAW_AUTO) != 0;
            Dev->ExperimentalTimestampHz = Info.ExperimentalTimestampHz;
            /* No console run has covered samples on a Direct3D 10 device, so it has to opt in. */
            if ((!IsD3D10 || ExperimentalMsaa) && (Info.Header.Reserved & MsaaCaps) == MsaaCaps)
            {
                Dev->HasMsaaRgba8 = TRUE;
                Dev->HasMsaaBgra8 = (Info.Header.Reserved & PS4GPU_INFO_MSAA_BGRA8) != 0;
                Dev->HasExperimentalMsaaSrgb =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_RGBA8_SRGB) != 0;
                Dev->HasExperimentalMsaaInteger =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_RGBA8_INTEGER) != 0;
                Dev->HasExperimentalMsaaPackedColor =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_PACKED_COLOR) != 0;
                Dev->HasExperimentalMsaaColor64 =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_COLOR64) != 0;
                Dev->HasExperimentalMsaaColor128 =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_COLOR128) != 0;
                Dev->HasExperimentalMsaaColorNarrow =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_COLOR_NARROW) != 0;
                Dev->HasExperimentalMsaaFormats =
                    (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_MSAA_FORMATS) != 0;
                Dev->HasExperimentalMsaaOpaqueFormats =
                    (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_MSAA_OPAQUE_FORMATS) != 0;
                Dev->HasExperimentalMsaaCenter = ExperimentalMsaa &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_CENTER) != 0;
                Dev->HasExperimentalMsaaPerSample =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_PER_SAMPLE) != 0;
                Dev->HasExperimentalMsaaCoverage = Dev->HasExperimentalMsaaPerSample &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_COVERAGE) != 0;
                Dev->HasExperimentalMsaaDepth =
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_DEPTH) != 0;
                Dev->HasExperimentalMsaaDepthSrv = Dev->HasExperimentalMsaaDepth &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_DEPTH_SRV) != 0;
                Dev->HasExperimentalMsaaD16Srv = Dev->HasExperimentalMsaaDepth &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_D16_SRV) != 0;
                Dev->HasExperimentalMsaaD32S8Srvs = Dev->HasExperimentalMsaaDepth &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_D32S8_SRVS) != 0;
                Dev->HasExperimentalMsaaD24S8 = Dev->HasExperimentalMsaaDepth &&
                    (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_MSAA_D24S8) != 0;
                Dev->HasExperimentalMsaaArray = ExperimentalMsaa &&
                    (Info.Header.Reserved & PS4GPU_INFO_EXPERIMENTAL_MSAA_ARRAY) != 0;
                Dev->HasMsaaTargets =
                    (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_MSAA_TARGETS) != 0;
                Dev->HasExperimentalMsaaDepthCopy = Dev->HasExperimentalMsaaDepth &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_DEPTH_COPY) != 0;
            }
            if (Info.Header.Reserved & PS4GPU_INFO_PREDICATED_DRAW_DISPATCH)
            {
                const BOOL HasValue = GetEnvironmentVariableW(L"PS4_D3D11_PREDICATION",
                    Enable, ARRAYSIZE(Enable)) == 1U;

                /* With 0 the CPU decides about every command, with 1 the GPU also about
                 * those whose predicate has not run on a console yet. */
                Dev->HasGpuPredication = !HasValue || Enable[0] != L'0';
                Dev->HasGpuPredicatedClear = Dev->HasGpuPredication &&
                    (Info.Header.Reserved & PS4GPU_INFO_PREDICATED_CLEAR) != 0;
                Dev->HasGpuPredicatedCopy = Dev->HasGpuPredication &&
                    (Info.Header.Reserved & PS4GPU_INFO_PREDICATED_COPY) != 0;
                Dev->HasExperimentalPredication = Dev->HasGpuPredicatedClear && Dev->HasGpuPredicatedCopy &&
                    HasValue && Enable[0] == L'1';
                Dev->HasGpuPredicatedMsaaResolve = Dev->HasExperimentalPredication &&
                    (Info.Header.Reserved & PS4GPU_INFO_MSAA_PREDICATED_RESOLVE) != 0;
            }
            Dev->HasHardwareResourceMinLod = (Info.Caps & PS4GPU_CAP_GFX3D_RESOURCE_MINLOD) != 0;
            Dev->HasTessellation = !IsD3D10 &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_TESS) != 0;
            Dev->HasTessellationGs = Dev->HasTessellation && Dev->HasPrivateGeometryGs &&
                (Adapter->UmdFeatures & PS4GPU_UMD_FEATURE_TESS_GS) != 0;
        }
    }
    /*
     * Without SDMA or graphics firmware no engine can run the 3D packets this
     * driver emits. Refuse the device so that DWM and applications select a
     * software adapter instead of presenting frames that were never drawn.
     */
    if ((Caps & PS4_D3D11_REQUIRED_CAPS) != PS4_D3D11_REQUIRED_CAPS)
        return DXGI_ERROR_UNSUPPORTED;
    if (Dev->HasUvdDecode && Dev->KTCallbacks.pfnEscapeCb != NULL)
    {
        NTSTATUS VideoStatus =
            Ps4KmtOpenUvdRuntime(Ps4VideoEscape, Dev, &Dev->UvdTransport);
        if (VideoStatus < 0)
        {
            Dev->UvdTransport = NULL;
            Dev->HasUvdDecode = FALSE;
        }
    }
    if (IsD3D10)
    {
        if (pCreateData->pUMCallbacks != NULL)
        {
            memcpy(&Dev->UMCallbacks,
                   pCreateData->pUMCallbacks,
                   sizeof(D3D10DDI_CORELAYER_DEVICECALLBACKS));
        }
    }
    else if (pCreateData->p11UMCallbacks != NULL)
    {
        Dev->UMCallbacks = *pCreateData->p11UMCallbacks;
    }
    Dev->DXGICallbacks =
        pCreateData->DXGIBaseDDI.pDXGIBaseCallbacks;
    Dev->CurrentBatch = 1ULL;

    Ps4InitDefaultDeviceStates(Dev);

    /* Create WDDM Node 0 context (allocates DMA command/allocation/patch buffers) */
    if (Dev->KTCallbacks.pfnCreateContextCb == NULL ||
        Dev->KTCallbacks.pfnRenderCb == NULL ||
        Dev->KTCallbacks.pfnAllocateCb == NULL ||
        Dev->KTCallbacks.pfnLockCb == NULL ||
        Dev->KTCallbacks.pfnUnlockCb == NULL)
    {
        return E_INVALIDARG;
    }

    ZeroMemory(&Ctx, sizeof(Ctx));
    Ctx.NodeOrdinal = 0;
    Ctx.EngineAffinity = 1;
    Ctx.pPrivateDriverData = &LargeBatch;
    Ctx.PrivateDriverDataSize = sizeof(LargeBatch);
    Hr = Dev->KTCallbacks.pfnCreateContextCb(Dev->hRTDevice.handle, &Ctx);
    if (FAILED(Hr))
        return Hr;

    Dev->hContext = Ctx.hContext;
    Dev->pCommandBuffer = (BYTE *)Ctx.pCommandBuffer;
    Dev->CommandBufferSize = Ctx.CommandBufferSize;
    Dev->pAllocationList = Ctx.pAllocationList;
    Dev->AllocationListSize = Ctx.AllocationListSize;
    Dev->pPatchLocationList = Ctx.pPatchLocationList;
    Dev->PatchLocationListSize = Ctx.PatchLocationListSize;

    /* Populate version-matched D3D10.0 or D3D11.0 DDI device function table */
    if (IsD3D10)
        Ps4PopulateDeviceFuncs10(pCreateData->pDeviceFuncs);
    else if (IsD3D11_1)
    {
        Ps4PopulateDeviceFuncs11_1(
            pCreateData->p11_1DeviceFuncs);
        if (pCreateData->ppfnRetrieveSubObject != NULL)
            *pCreateData->ppfnRetrieveSubObject =
                Ps4RetrieveSubObject;
    }
    else
    {
        Ps4PopulateDeviceFuncs(pCreateData->p11DeviceFuncs);
        if (pCreateData->ppfnRetrieveSubObject != NULL)
            *pCreateData->ppfnRetrieveSubObject = Ps4RetrieveSubObject;
    }

    /* Populate DXGI Base DDI function table (1.0 for D3D10, 1.1 for D3D11) */
    if (IsD3D10)
    {
        if (pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions != NULL)
        {
            DXGI_DDI_BASE_FUNCTIONS *Dxgi = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions;
            Dxgi->pfnPresent = Ps4DxgiPresent;
            Dxgi->pfnGetGammaCaps = Ps4DxgiGetGammaCaps;
            Dxgi->pfnSetDisplayMode = Ps4DxgiSetDisplayMode;
            Dxgi->pfnSetResourcePriority = Ps4DxgiSetResourcePriority;
            Dxgi->pfnQueryResourceResidency = Ps4DxgiQueryResourceResidency;
            Dxgi->pfnRotateResourceIdentities = Ps4DxgiRotateResourceIdentities;
            Dxgi->pfnBlt = Ps4DxgiBlt;
        }
    }
    else if (pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions2 != NULL)
    {
        DXGI1_1_DDI_BASE_FUNCTIONS *Dxgi = pCreateData->DXGIBaseDDI.pDXGIDDIBaseFunctions2;
        Dxgi->pfnPresent = Ps4DxgiPresent;
        Dxgi->pfnGetGammaCaps = Ps4DxgiGetGammaCaps;
        Dxgi->pfnSetDisplayMode = Ps4DxgiSetDisplayMode;
        Dxgi->pfnSetResourcePriority = Ps4DxgiSetResourcePriority;
        Dxgi->pfnQueryResourceResidency = Ps4DxgiQueryResourceResidency;
        Dxgi->pfnRotateResourceIdentities = Ps4DxgiRotateResourceIdentities;
        Dxgi->pfnBlt = Ps4DxgiBlt;
        Dxgi->pfnResolveSharedResource = Ps4DxgiResolveSharedResource;
    }

    Dev->HtileEpoch = 1U;
    Dev->DepthInVram = Ps4ReadParameter("UmdDepthInVram", 0) == 1;
    Dev->StageUpdates = Ps4ReadParameter("UmdStagedUpdates", 1) != 0;

    /* A lookup takes locks and memory, so draws do not ask again. */
    Dev->DumpDraws = GetEnvironmentVariableA("PS4_D3D11_DXBC_DUMP_DIR", NULL, 0) != 0;

    Ps4UmdStatsInitialize();
    if (Ps4UmdStatsPresents != 0)
    {
        static volatile LONG Counting;
        CHAR Kernel[PS4_KERNEL_TIMES_TEXT];

        /* The first device of the process sets the starting point of the kernel counters. */
        if (InterlockedExchange(&Counting, 1) == 0)
            Ps4DescribeKernelTimes(Dev, Kernel, sizeof(Kernel));
    }
    return S_OK;
}

static HRESULT APIENTRY
Ps4CloseAdapter(D3D10DDI_HADAPTER hAdapter)
{
    PS4_D3D11_ADAPTER *Adapter = (PS4_D3D11_ADAPTER *)hAdapter.pDrvPrivate;
    Ps4Free(Adapter);
    return S_OK;
}

static HRESULT APIENTRY
Ps4GetSupportedVersions(
    D3D10DDI_HADAPTER hAdapter,
    UINT32 *puEntries,
    UINT64 *pSupportedDDIInterfaceVersions)
{
    static const UINT64 Versions[] =
    {
        D3D10_0_DDI_SUPPORTED,
        D3D11_0_DDI_SUPPORTED,
        D3D11_0_7_DDI_SUPPORTED,
        D3D11_1_DDI_SUPPORTED,
    };
    const UINT32 Count = (UINT32)(sizeof(Versions) / sizeof(Versions[0]));

    (VOID)hAdapter;
    if (puEntries == NULL)
        return E_INVALIDARG;

    if (pSupportedDDIInterfaceVersions == NULL)
    {
        *puEntries = Count;
        return S_OK;
    }

    if (*puEntries < Count)
    {
        *puEntries = Count;
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

    memcpy(pSupportedDDIInterfaceVersions, Versions, sizeof(Versions));
    *puEntries = Count;
    return S_OK;
}

static BOOL
Ps4ReportsFeatureLevel11(const PS4_D3D11_ADAPTER *Adapter)
{
    WCHAR Value[2];

    if (Adapter == NULL)
        return FALSE;
#if defined(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11)
    if (Ps4D3d11CanAdvertiseFl11(PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK, Adapter->Fl11HardwareQualified))
        return TRUE;
#endif
    return Ps4D3d11TestsFl11(Adapter->UmdFeatures,
        GetEnvironmentVariableW(L"PS4_D3D11_FL11", Value, ARRAYSIZE(Value)) == 1U && Value[0] == L'1');
}

static HRESULT APIENTRY
Ps4GetCaps(
    D3D10DDI_HADAPTER hAdapter,
    const D3D10_2DDIARG_GETCAPS *pData)
{
    PS4_D3D11_ADAPTER *Adapter = (PS4_D3D11_ADAPTER *)hAdapter.pDrvPrivate;
    if (pData == NULL || pData->pData == NULL)
        return E_INVALIDARG;

    switch (pData->Type)
    {
        case D3D11DDICAPS_3DPIPELINESUPPORT:
            if (pData->DataSize < sizeof(D3D11DDI_3DPIPELINESUPPORT_CAPS))
                return E_INVALIDARG;
            ((D3D11DDI_3DPIPELINESUPPORT_CAPS *)pData->pData)->Caps =
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_0) |
                D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_10_1)
                | (Ps4ReportsFeatureLevel11(Adapter)
                    ? D3D11DDI_ENCODE_3DPIPELINESUPPORT_CAP(D3D11DDI_3DPIPELINELEVEL_11_0)
                    : 0U);
            return S_OK;

        case D3D11DDICAPS_THREADING:
            if (pData->DataSize < sizeof(D3D11DDI_THREADING_CAPS))
                return E_INVALIDARG;
            ((D3D11DDI_THREADING_CAPS *)pData->pData)->Caps = 0;
            return S_OK;

        case D3D11DDICAPS_SHADER:
            if (pData->DataSize < sizeof(D3D11DDI_SHADER_CAPS))
                return E_INVALIDARG;
            ((D3D11DDI_SHADER_CAPS *)pData->pData)->Caps = 0;
            return S_OK;

        case D3D11_1DDICAPS_ARCHITECTURE_INFO:
            if (pData->DataSize < sizeof(D3D11_1DDI_ARCHITECTURE_INFO_DATA))
                return E_INVALIDARG;
            ((D3D11_1DDI_ARCHITECTURE_INFO_DATA *)pData->pData)->TileBasedDeferredRenderer = FALSE;
            return S_OK;

        case D3D11_1DDICAPS_D3D11_OPTIONS:
        case D3D11_1DDICAPS_SHADER_MIN_PRECISION_SUPPORT:
        case D3DWDDM1_3DDICAPS_D3D11_OPTIONS1:
        case D3DWDDM2_0DDICAPS_D3D11_OPTIONS2:
        case D3DWDDM2_0DDICAPS_D3D11_OPTIONS3:
            ZeroMemory(pData->pData, pData->DataSize);
            return S_OK;

        case D3DWDDM2_0DDICAPS_MEMORY_ARCHITECTURE:
            if (pData->DataSize < sizeof(D3DWDDM2_0DDI_MEMORY_ARCHITECTURE_CAPS))
                return E_INVALIDARG;
            /* PlayStation 4 has unified GDDR5 memory shared between CPU and GPU */
            ((D3DWDDM2_0DDI_MEMORY_ARCHITECTURE_CAPS *)pData->pData)->UMA = TRUE;
            ((D3DWDDM2_0DDI_MEMORY_ARCHITECTURE_CAPS *)pData->pData)->CacheCoherent = FALSE;
            return S_OK;

#if defined(PS4D3D11_ENABLE_PUBLIC_GPUVA)
        case D3DWDDM2_0DDICAPS_GPUVA_CAPS:
            if (pData->DataSize < sizeof(D3DWDDM2_0DDI_GPUVA_CAPS_DATA))
                return E_INVALIDARG;
            ((D3DWDDM2_0DDI_GPUVA_CAPS_DATA *)pData->pData)
                ->MaxGPUVirtualAddressBitsPerResource =
                    30U;
            return S_OK;
#endif

        default:
            return E_NOTIMPL;
    }
}

static VOID
Ps4QueryUmdPrivateInfo(
    PS4_D3D11_ADAPTER *Adapter)
{
    PS4GPU_UMD_PRIVATE_INFO Info = {0};
    D3DDDICB_QUERYADAPTERINFO Query = {0};

    if (Adapter == NULL ||
        Adapter->AdapterCallbacks.pfnQueryAdapterInfoCb == NULL)
        return;
    Query.pPrivateDriverData = &Info;
    Query.PrivateDriverDataSize = sizeof(Info);
    if (FAILED(Adapter->AdapterCallbacks.pfnQueryAdapterInfoCb(
            Adapter->hRTAdapter.handle, &Query)) ||
        Info.Magic != PS4GPU_UMD_PRIVATE_MAGIC ||
        Info.Version != PS4GPU_UMD_PRIVATE_VERSION ||
        Info.Fl11HardwareRequired != PS4GPU_FL11_HARDWARE_REQUIRED_MASK)
        return;
    Adapter->Fl11HardwareQualified =
        Info.Fl11HardwareQualified & Info.Fl11HardwareRequired;
    Adapter->UmdFeatures = Info.Features;
}

HRESULT APIENTRY
OpenAdapter10(D3D10DDIARG_OPENADAPTER *pOpenData)
{
    PS4_D3D11_ADAPTER *Adapter;

    if (pOpenData == NULL || pOpenData->pAdapterFuncs == NULL)
        return E_INVALIDARG;

    Adapter = (PS4_D3D11_ADAPTER *)Ps4Alloc(sizeof(*Adapter));
    if (Adapter == NULL)
        return E_OUTOFMEMORY;

    Adapter->hRTAdapter = pOpenData->hRTAdapter;
    Adapter->Interface = pOpenData->Interface;
    Adapter->Version = pOpenData->Version;
    if (pOpenData->pAdapterCallbacks != NULL)
        Adapter->AdapterCallbacks = *pOpenData->pAdapterCallbacks;
    Ps4QueryUmdPrivateInfo(Adapter);

    pOpenData->hAdapter.pDrvPrivate = Adapter;
    pOpenData->pAdapterFuncs->pfnCalcPrivateDeviceSize = Ps4CalcPrivateDeviceSize;
    pOpenData->pAdapterFuncs->pfnCreateDevice = Ps4CreateDevice;
    pOpenData->pAdapterFuncs->pfnCloseAdapter = Ps4CloseAdapter;
    return S_OK;
}

HRESULT APIENTRY
OpenAdapter10_2(D3D10DDIARG_OPENADAPTER *pOpenData)
{
    PS4_D3D11_ADAPTER *Adapter;

    if (pOpenData == NULL || pOpenData->pAdapterFuncs_2 == NULL)
        return E_INVALIDARG;

    Adapter = (PS4_D3D11_ADAPTER *)Ps4Alloc(sizeof(*Adapter));
    if (Adapter == NULL)
        return E_OUTOFMEMORY;

    Adapter->hRTAdapter = pOpenData->hRTAdapter;
    Adapter->Interface = pOpenData->Interface;
    Adapter->Version = pOpenData->Version;
    if (pOpenData->pAdapterCallbacks != NULL)
        Adapter->AdapterCallbacks = *pOpenData->pAdapterCallbacks;
    Ps4QueryUmdPrivateInfo(Adapter);

    pOpenData->hAdapter.pDrvPrivate = Adapter;
    pOpenData->pAdapterFuncs_2->pfnCalcPrivateDeviceSize = Ps4CalcPrivateDeviceSize;
    pOpenData->pAdapterFuncs_2->pfnCreateDevice = Ps4CreateDevice;
    pOpenData->pAdapterFuncs_2->pfnCloseAdapter = Ps4CloseAdapter;
    pOpenData->pAdapterFuncs_2->pfnGetSupportedVersions = Ps4GetSupportedVersions;
    pOpenData->pAdapterFuncs_2->pfnGetCaps = Ps4GetCaps;
    return S_OK;
}

BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID Reserved)
{
    (VOID)Reserved;
    if (Reason == DLL_PROCESS_ATTACH)
        DisableThreadLibraryCalls(hInstance);
    return TRUE;
}
