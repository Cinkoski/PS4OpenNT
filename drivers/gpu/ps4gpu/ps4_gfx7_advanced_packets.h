/*
 * PROJECT:     LiberNT PS4 GPU miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Experimental GFX7 packet builders for additional D3D11 stages
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#include <ps4/ps4gfx7_samples.h>
#include <ps4/ps4gfx7_msaa.h>
#include "ps4_gfx7_msaa_probe_address.h"

/* Register addresses and fields: AMD gfx_7_2_{d,sh_mask,enum}.h.
 * These builders take trusted, prevalidated state, not WDDM DMA records. */
#define PS4_GFX7_REG_DB_EQAA               0xA201UL
#define PS4_GFX7_REG_DB_Z_INFO             0xA010UL
#define PS4_GFX7_REG_COLOR0_ATTRIB         0xA31DUL
#define PS4_GFX7_REG_PA_SC_MODE_CNTL_0     0xA292UL
#define PS4_GFX7_REG_CENTROID_PRIORITY_0   0xA2F5UL
#define PS4_GFX7_REG_AA_CONFIG             0xA2F8UL
#define PS4_GFX7_REG_AA_SAMPLE_LOCS         0xA2FEUL
#define PS4_GFX7_REG_AA_MASK               0xA30EUL
#define PS4_GFX7_REG_GS_MODE               0xA290UL
#define PS4_GFX7_REG_ESGS_RING_ITEMSIZE    0xA2ABUL
#define PS4_GFX7_REG_GS_OUT_PRIM_TYPE      0xA29BUL
#define PS4_GFX7_REG_GS_MAX_VERT_OUT       0xA2CEUL
#define PS4_GFX7_REG_GS_VERT_ITEMSIZE       0xA2D7UL
#define PS4_GFX7_REG_GS_INSTANCE_CNT        0xA2E4UL
#define PS4_GFX7_REG_SHADER_STAGES_EN       0xA2D5UL
#define PS4_GFX7_REG_LS_HS_CONFIG           0xA2D6UL
#define PS4_GFX7_REG_TF_PARAM              0xA2DBUL
#define PS4_GFX7_REG_STRMOUT_CONFIG        0xA2E5UL
#define PS4_GFX7_REG_STRMOUT_BUFFER_SIZE_0  0xA2B4UL
#define PS4_GFX7_REG_HOS_MAX_TESS_LEVEL    0xA286UL
#define PS4_GFX7_REG_PGM_LO_LS             0x2D48UL
#define PS4_GFX7_REG_PGM_RSRC1_LS          0x2D4AUL
#define PS4_GFX7_REG_PGM_RSRC2_LS          0x2D4BUL

typedef struct _PS4_GFX7_STAGE
{
    ULONGLONG Address;
    ULONG Rsrc1;
    ULONG Rsrc2;
} PS4_GFX7_STAGE;

static __inline BOOLEAN
Ps4Gfx7StageAddressValid(const PS4_GFX7_STAGE *Stage)
{
    return Stage->Address != 0ULL && Stage->Address < (1ULL << 48) && (Stage->Address & 255ULL) == 0ULL;
}

static __inline VOID
Ps4Gfx7EmitStage(PPS4_IB_BUILDER Ib, ULONG PgmLo, const PS4_GFX7_STAGE *Stage)
{
    Ps4IbSetShRegSeq(Ib, PgmLo, 4UL, FALSE);
    Ps4IbWrite(Ib, (ULONG)(Stage->Address >> 8));
    Ps4IbWrite(Ib, (ULONG)(Stage->Address >> 40));
    Ps4IbWrite(Ib, Stage->Rsrc1);
    Ps4IbWrite(Ib, Stage->Rsrc2);
}

static __inline ULONG
Ps4Gfx7MsaaLogSamples(ULONG Samples)
{
    return Samples == 4UL ? 2UL : Samples == 8UL ? 3UL : 0UL;
}

static __inline BOOLEAN
Ps4Gfx7EmitZpassControl(PPS4_IB_BUILDER Ib, ULONG Samples)
{
    ULONG Rate = Ps4Gfx7MsaaLogSamples(Samples);
    if (Samples != 1UL && Rate == 0UL)
        return FALSE;

    /* GFX7 DB_COUNT_CONTROL.SAMPLE_RATE [6:4] is log2(coverage samples). */
    Ps4IbSetContextReg(Ib, mmDB_COUNT_CONTROL, CIK_DB_COUNT_OCCLUSION | (Rate << 4));
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7LinearDmaValid(ULONGLONG Src, ULONGLONG Dst, ULONG Bytes)
{
    const ULONGLONG Limit = 1ULL << 40;
    return Src && Dst && Bytes && Src <= Limit - Bytes && Dst <= Limit - Bytes &&
           (Src == Dst || Src + Bytes <= Dst || Dst + Bytes <= Src);
}

static __inline VOID
Ps4Gfx7EmitLinearDma(PPS4_IB_BUILDER Ib, ULONGLONG Src, ULONGLONG Dst, ULONG Bytes)
{
    /* CIK DMA_DATA: both addresses through L2, CP_SYNC on the ME. */
    const ULONG MaxChunk = 0x1FFFFCUL;
    while (Bytes && !Ib->Overflow)
    {
        ULONG Chunk = Bytes > MaxChunk ? MaxChunk : Bytes;
        Ps4IbWrite(Ib, PM4_PACKET3(0x50UL, 5UL));
        Ps4IbWrite(Ib, (1UL << 31) | (3UL << 29) | (3UL << 20));
        Ps4IbWrite(Ib, (ULONG)Src);
        Ps4IbWrite(Ib, (ULONG)(Src >> 32));
        Ps4IbWrite(Ib, (ULONG)Dst);
        Ps4IbWrite(Ib, (ULONG)(Dst >> 32));
        Ps4IbWrite(Ib, Chunk);
        Bytes -= Chunk;
        Src += Chunk;
        Dst += Chunk;
    }
}

/* DMA_DATA with SRC_SEL = data, otherwise like Ps4Gfx7EmitLinearDma. Less than 2 MB of DWORDs. */
static __inline VOID
Ps4Gfx7EmitDmaFill(PPS4_IB_BUILDER Ib, ULONG Value, ULONGLONG Dst, ULONG Bytes)
{
    Ps4IbWrite(Ib, PM4_PACKET3(0x50UL, 5UL));
    Ps4IbWrite(Ib, (1UL << 31) | (2UL << 29) | (3UL << 20));
    Ps4IbWrite(Ib, Value);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, (ULONG)Dst);
    Ps4IbWrite(Ib, (ULONG)(Dst >> 32));
    Ps4IbWrite(Ib, Bytes);
}

static __inline BOOLEAN
Ps4Gfx7RectDmaValid(const PS4_3D_COPY_RECT *Rect, ULONGLONG Src, ULONGLONG Dst, BOOLEAN EqualPitch)
{
    const ULONGLONG Limit = 1ULL << 40;
    if (!Src || !Dst || Rect->SrcEnd > Limit || Rect->DstEnd > Limit ||
        Src > Limit - Rect->SrcEnd || Dst > Limit - Rect->DstEnd)
        return FALSE;
    return (EqualPitch && Src + Rect->SrcStart == Dst + Rect->DstStart) ||
           Src + Rect->SrcEnd <= Dst + Rect->DstStart || Dst + Rect->DstEnd <= Src + Rect->SrcStart;
}

static __inline VOID
Ps4Gfx7EmitRectDma(PPS4_IB_BUILDER Ib, const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_COPY_RECT *Rect,
                  ULONGLONG Src, ULONGLONG Dst)
{
    ULONG Row;
    const ULONGLONG Total = (ULONGLONG)Rect->RowBytes * Cmd->CopyHeight;
    Src += Rect->SrcStart;
    Dst += Rect->DstStart;
    if (Cmd->SrcPitchBytes == Rect->RowBytes && Cmd->DstPitchBytes == Rect->RowBytes && Total <= MAXULONG)
    {
        Ps4Gfx7EmitLinearDma(Ib, Src, Dst, (ULONG)Total);
        return;
    }
    for (Row = 0; Row < Cmd->CopyHeight && !Ib->Overflow; ++Row)
    {
        Ps4Gfx7EmitLinearDma(Ib, Src, Dst, Rect->RowBytes);
        Src += Cmd->SrcPitchBytes;
        Dst += Cmd->DstPitchBytes;
    }
}

/* PS4 Slim: HDP uses its own golden value; DMIF mirrors the raw GFX readback. */
static __inline BOOLEAN
Ps4Gfx7ResolveProbeAddressConfigValid(ULONG Expected, ULONG Gfx, ULONG Hdp, ULONG Dmif)
{
    return Gfx == Expected ||
           (Expected == 0x12011003UL && Gfx == 0x10000000UL &&
            Hdp == 0x12010001UL && Dmif == 0x10000000UL);
}

static __inline BOOLEAN
Ps4Gfx7EmitMsaaRasterState(PPS4_IB_BUILDER Ib, ULONG Samples, ULONG SampleMask, BOOLEAN PerSample, BOOLEAN Center,
                          ULONG ScMode0, ULONG ScMode1)
{
    ULONG Packed[4] = {0}, Priority[2] = {0}, Distances[8];
    ULONG LocationsX, LocationsY;
    ULONG i, j, Rank, LogSamples = Ps4Gfx7MsaaLogSamples(Samples), MaxDistance, Mask, Eqaa;

    if (!LogSamples)
        return FALSE;
    LocationsX = Center ? 0UL : Samples == 4UL ? PS4_GFX7_SAMPLES_4_X : PS4_GFX7_SAMPLES_8_X;
    LocationsY = Center ? 0UL : Samples == 4UL ? PS4_GFX7_SAMPLES_4_Y : PS4_GFX7_SAMPLES_8_Y;
    MaxDistance = Center ? 0UL : Samples == 4UL ? 6UL : 7UL;

    for (i = 0; i < Samples; ++i)
    {
        ULONG PackedX = (LocationsX >> (4UL * i)) & 15UL;
        ULONG PackedY = (LocationsY >> (4UL * i)) & 15UL;
        LONG X = (LONG)(PackedX ^ 8UL) - 8L;
        LONG Y = (LONG)(PackedY ^ 8UL) - 8L;
        ULONG Byte = PackedX | (PackedY << 4);
        Packed[i / 4] |= Byte << ((i % 4) * 8);
        Distances[i] = (ULONG)(X * X + Y * Y);
    }
    for (i = 0; i < Samples; ++i)
    {
        Rank = 0;
        for (j = 0; j < Samples; ++j)
            if (Distances[j] < Distances[i] || (Distances[j] == Distances[i] && j < i))
                ++Rank;
        for (j = Rank; j < 16UL; j += Samples)
            Priority[j / 8] |= i << ((j % 8) * 4);
    }
    Mask = SampleMask & ((1UL << Samples) - 1UL);
    Mask |= Mask << 16;
    Eqaa = LogSamples | ((PerSample ? LogSamples : 0UL) << 4) |
           (LogSamples << 8) | (LogSamples << 12) | (1UL << 16);

    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_DB_EQAA, Eqaa);
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_PA_SC_MODE_CNTL_0, 2UL);
    Ps4IbWrite(Ib, ScMode0 | 1UL);
    Ps4IbWrite(Ib, (ScMode1 & ~(1UL << 16)) | (PerSample ? 1UL << 16 : 0UL));
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_CENTROID_PRIORITY_0, 2UL);
    Ps4IbWrite(Ib, Priority[0]);
    Ps4IbWrite(Ib, Priority[1]);
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_AA_CONFIG, LogSamples | (1UL << 4) |
                       (MaxDistance << 13) | (LogSamples << 20));
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_AA_SAMPLE_LOCS, 16UL);
    for (i = 0; i < 4UL; ++i)
        for (j = 0; j < 4UL; ++j)
            Ps4IbWrite(Ib, Packed[j]);
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_AA_MASK, 2UL);
    Ps4IbWrite(Ib, Mask);
    Ps4IbWrite(Ib, Mask);
    return !Ib->Overflow;
}

static __inline BOOLEAN
Ps4Gfx7EmitMsaaSurfaceSamples(PPS4_IB_BUILDER Ib, ULONG Samples, ULONG ColorSlot, ULONG ColorAttrib,
                              const ULONG *DepthZInfo)
{
    ULONG LogSamples = Ps4Gfx7MsaaLogSamples(Samples);
    if (!LogSamples || ColorSlot >= PS4_3D_MAX_RTVS)
        return FALSE;
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_COLOR0_ATTRIB + 15UL * ColorSlot,
                      (ColorAttrib & ~0x1F000UL) | (LogSamples << 12) | (LogSamples << 15));
    if (DepthZInfo != NULL)
        Ps4IbSetContextReg(Ib, PS4_GFX7_REG_DB_Z_INFO, (*DepthZInfo & ~0xCUL) | (LogSamples << 2));
    return !Ib->Overflow;
}

static __inline BOOLEAN
Ps4Gfx7BuildFmaskDesc(ULONGLONG Address, ULONG Width, ULONG Height, ULONG Pitch, ULONG Samples, ULONG *Desc)
{
    if (!Address || (Address & 255ULL) || Address >= (1ULL << 40) ||
        !Width || !Height || Width > Pitch || Height > 16384UL || Pitch > 16384UL ||
        !Ps4Gfx7MsaaLogSamples(Samples))
        return FALSE;
    Desc[0] = (ULONG)(Address >> 8);
    Desc[1] = ((Samples == 4UL ? 49UL : 54UL) << 20) | (4UL << 26);
    Desc[2] = (Width - 1UL) | ((Height - 1UL) << 14);
    Desc[3] = (9UL << 28) | (14UL << 20) | 0x924UL;
    Desc[4] = (Pitch - 1UL) << 13;
    Desc[5] = Desc[6] = Desc[7] = 0UL;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7BuildProbeFmaskArrayDesc(ULONGLONG Address, ULONG Width, ULONG Height, ULONG Pitch, ULONG Samples,
                               ULONG Layers, ULONG First, ULONG Count, ULONG *Desc)
{
    if (Layers > 2048UL || First >= Layers || !Count || Count > Layers - First ||
        !Ps4Gfx7BuildFmaskDesc(Address, Width, Height, Pitch, Samples, Desc))
        return FALSE;
    Desc[3] |= 4UL << 28; /* 2D_ARRAY, not 2D_MSAA_ARRAY. */
    Desc[4] |= Layers - 1UL;
    Desc[5] = First | ((First + Count - 1UL) << 13);
    return TRUE;
}

typedef struct _PS4_GFX7_MSAA_PROBE_RELOCATION
{
    PS4_GFX7_MSAA_PROBE_LAYOUT Layout;
    ULONGLONG ColorBase;
    ULONG Color[8], Fmask[8];
} PS4_GFX7_MSAA_PROBE_RELOCATION;

/* PatchOffset identifies an array allocation envelope, never the first visible layer. */
static __inline BOOLEAN
Ps4Gfx7RelocateProbeMsaaView(const PS4_GFX7_MSAA_PROBE_VIEW *View, ULONGLONG Allocation,
                           ULONGLONG AllocationBytes, ULONGLONG PatchOffset, PS4_GFX7_MSAA_PROBE_RELOCATION *Result)
{
    const ULONGLONG Limit = 1ULL << 40;
    const ULONG RgbaSelect = 0xFACUL;
    PS4_GFX7_MSAA_PROBE_RELOCATION Out = {0};

    if (!Allocation || Allocation >= Limit || AllocationBytes > Limit - Allocation ||
        PatchOffset >= AllocationBytes || (PatchOffset & 255ULL) ||
        !Ps4Gfx7ProbeMsaaLayout(View, &Out.Layout) ||
        !Ps4Gfx7PlaceMsaa(Allocation + PatchOffset, AllocationBytes - PatchOffset, Out.Layout.Bytes, &Out.ColorBase))
        return FALSE;

    Out.Color[0] = (ULONG)(Out.ColorBase >> 8);
    Out.Color[1] = CIK_IMG_DATA_FORMAT_8_8_8_8 << 20;
    Out.Color[2] = (View->Width - 1UL) | ((View->Height - 1UL) << 14);
    Out.Color[3] = (15UL << 28) | (14UL << 20) | (Ps4Gfx7MsaaLogSamples(View->Samples) << 16) | RgbaSelect;
    Out.Color[4] = (View->Layers - 1UL) | ((Out.Layout.Color.Pitch - 1UL) << 13);
    Out.Color[5] = View->First | ((View->First + View->Count - 1UL) << 13);
    if (View->HasFmask &&
        !Ps4Gfx7BuildProbeFmaskArrayDesc(Out.ColorBase + Out.Layout.FmaskOffset, View->Width, View->Height,
                                       Out.Layout.Fmask.Pitch, View->Samples, View->Layers, View->First,
                                       View->Count, Out.Fmask))
        return FALSE;
    *Result = Out;
    return TRUE;
}

static __inline ULONG
Ps4Gfx7ProbeFmaskWord(ULONG Samples, ULONG Rotate)
{
    ULONG Word = 0, I, Bits = Samples == 4UL ? 2UL : 4UL;
    for (I = 0; I < Samples; ++I)
        Word |= ((I + Rotate) % Samples) << (I * Bits);
    return Word;
}

static __inline BOOLEAN
Ps4Gfx7LiverpoolMsaaDepth(ULONG Width, ULONG Height, ULONG Samples, ULONG ZBytes, BOOLEAN HasStencil,
                         const ULONG *Tile, const ULONG *Macro, PS4_GFX7_MSAA_DEPTH *Depth)
{
    ULONG LogSamples = Ps4Gfx7MsaaLogSamples(Samples), Split, Mode, ArrayMode, Pipe;
    PS4_GFX7_MSAA_DEPTH Out = {0};

    if (!LogSamples || (ZBytes != 2UL && ZBytes != 4UL))
        return FALSE;
    /* AddrLib uses depth tile 1 for 4x and tile 2 for 8x when TC/HTILE is disabled.
     * Both planes reach the same split size: 128 or 256 bytes per microtile. */
    Split = LogSamples - 1UL;
    ArrayMode = (Tile[Split] >> 2) & 15UL;
    Pipe = (Tile[Split] >> 6) & 31UL;
    Mode = Macro[Split];
    if (ArrayMode != 4UL || Pipe != 12UL || ((Tile[Split] >> 22) & 7UL) != 2UL ||
        ((Tile[Split] >> 11) & 7UL) != Split ||
        !Ps4Gfx7LiverpoolMacroPlane(Width, Height, ZBytes * Samples, Mode, &Out.Z) ||
        (HasStencil && !Ps4Gfx7LiverpoolMacroPlane(Width, Height, Samples, Mode, &Out.Stencil)))
        return FALSE;

    Out.DepthInfo = (ArrayMode << 4) | (Pipe << 8) | ((Mode & 255UL) << 13);
    Out.ZInfo = (ZBytes == 2UL ? 1UL : 3UL) | (LogSamples << 2) | (Split << 13) | (1UL << 31);
    Out.ZTileIndex = Split;
    if (HasStencil)
        Out.StencilInfo = 1UL | (Split << 13);
    *Depth = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7ResolveSrgbSource(const ULONG *Src)
{
    return (Src[1] & 0x3FF00000UL) == ((CIK_IMG_DATA_FORMAT_8_8_8_8 << 20) | (CIK_IMG_NUM_FORMAT_SRGB << 26));
}

/* The user SGPRs of the clear shader: two for a compressed 16-bit export, four for 32-bit
 * channels. The CB does not clamp integers, so each value already fits its channel. */
static __inline ULONG
Ps4Gfx7PackMsaaIntegerClear(const float *Color, ULONG Format, PULONG Packed)
{
    BOOLEAN Signed;
    ULONG Bits = Ps4WddmIntegerFormatBits(Format, &Signed), Values[4], i;

    if (!Bits)
        return 0UL;
    for (i = 0; i < 4UL; ++i)
        Values[i] = Ps4WddmFloatToClearInteger(Color[i], Bits == 10UL && i == 3UL ? 2UL : Bits, Signed);
    if (Bits == 32UL)
    {
        for (i = 0; i < 4UL; ++i)
            Packed[i] = Values[i];
        return 4UL;
    }
    for (i = 0; i < 2UL; ++i)
        Packed[i] = (Values[2UL * i] & 0xFFFFUL) | (Values[2UL * i + 1UL] << 16);
    return 2UL;
}

/* The probes of the MSAA formats clear every sample, draw the even ones and resolve the mix. */
#define PS4_GFX7_MSAA_PROBE_CLEARED  0UL
#define PS4_GFX7_MSAA_PROBE_DRAWN    1UL
#define PS4_GFX7_MSAA_PROBE_RESOLVED 2UL

static __inline ULONG
Ps4Gfx7MsaaProbeChannelBytes(ULONG Format)
{
    return Format == PS4_3D_FMT_R16_SNORM || Format == PS4_3D_FMT_R16G16_SNORM ||
           Format == PS4_3D_FMT_R16G16B16A16_SNORM || Format == PS4_3D_FMT_B5G6R5_UNORM ? 2UL : 1UL;
}

static __inline const float *
Ps4Gfx7MsaaProbeClearColor(ULONG Format)
{
    static const float Colors[3][4] =
    {
        {-0.5f, 0.25f, 0.75f, -1.0f}, {-3.5f, 17.5f, 5.0e9f, 42.75f}, {-3.0e9f, -18.5f, 126.75f, 3.5f}
    };
    BOOLEAN Signed;
    ULONG Bits = Ps4WddmIntegerFormatBits(Format, &Signed);

    return Colors[Bits ? (Signed ? 2UL : 1UL) : 0UL];
}

/* Compare one channel in storage order. An integer channel is the 32-bit value that the
 * shader loads, any other the raw bits, which may be off by one because of the rounding. */
static __inline BOOLEAN
Ps4Gfx7MsaaProbeChannelMatches(ULONG Format, ULONG Stage, ULONG Channel, ULONG Got)
{
    static const LONG Quarters[4] = {-2, 1, 3, -4};
    static const UCHAR Bgra[3][4] = {{225, 137, 0, 0}, {255, 255, 255, 255}, {240, 207, 188, 128}};
    static const UCHAR Bgrx[3][3] = {{191, 64, 0}, {255, 255, 255}, {223, 159, 127}};
    static const UCHAR Bgr565[3][3] = {{23, 16, 0}, {31, 63, 31}, {27, 39, 15}};
    static const UCHAR Drawn[4] = {0x71, 0x13, 0x2B, 0x35}; /* Ps4GcnPsMsaaIntegerDraw */
    const ULONG ChannelBytes = Ps4Gfx7MsaaProbeChannelBytes(Format);
    BOOLEAN Signed;
    ULONG Bits = Ps4WddmIntegerFormatBits(Format, &Signed);
    LONG Want, Value = (LONG)Got;

    if (Bits)
    {
        ULONG Channels = Bits == 10UL ? 4UL : Ps4WddmMsaaColorBpp(Format) * 8UL / Bits;
        if (Channel >= Channels)
            return Got == (Channel == 3UL ? 1UL : 0UL);
        if (Bits == 10UL && Channel == 3UL)
            Bits = 2UL;
        if (Stage == PS4_GFX7_MSAA_PROBE_CLEARED)
            return Got == Ps4WddmFloatToClearInteger(Ps4Gfx7MsaaProbeClearColor(Format)[Channel], Bits, Signed);
        /* The shader does not clamp to 2 bits as a translated one does: any alpha is fine. */
        return Bits == 2UL ? Got < 4UL : Got == (Bits == 32UL ? 0x3F800000UL : Drawn[Channel]);
    }
    if (Format == PS4_3D_FMT_B5G6R5_UNORM)
    {
        const LONG B = (LONG)(Got & 31UL) - Bgr565[Stage][0], G = (LONG)((Got >> 5) & 63UL) - Bgr565[Stage][1];
        const LONG R = (LONG)((Got >> 11) & 31UL) - Bgr565[Stage][2];

        return B >= -1L && B <= 1L && G >= -1L && G <= 1L && R >= -1L && R <= 1L;
    }
    if (Format == PS4_3D_FMT_B8G8R8X8_UNORM && Channel == 3UL)
        return TRUE;
    if (Format == PS4_3D_FMT_B8G8R8A8_SRGB)
        Want = Bgra[Stage][Channel];
    else if (Format == PS4_3D_FMT_B8G8R8X8_UNORM)
        Want = Bgrx[Stage][Channel];
    else
    {
        const BOOLEAN Alpha = Format == PS4_3D_FMT_A8_UNORM;
        LONG Clear = Alpha ? 0L : Quarters[Channel];
        const LONG Max = Alpha ? 255L : ChannelBytes == 2UL ? 32767L : 127L;

        Want = Stage == PS4_GFX7_MSAA_PROBE_CLEARED ? Clear * Max / 4L :
               Stage == PS4_GFX7_MSAA_PROBE_DRAWN ? Max : (Clear + 4L) * Max / 8L;
        if (!Alpha)
            Value = ChannelBytes == 2UL ? (LONG)(Got ^ 0x8000UL) - 0x8000L : (LONG)(Got ^ 0x80UL) - 0x80L;
    }
    return Value - Want >= -1L && Value - Want <= 1L;
}

/* Formats that the resolve shaders average in the encoding of the target. */
static __inline BOOLEAN
Ps4Gfx7ResolvableImageFormat(ULONG Format)
{
    ULONG Number = (Format >> 26) & 15UL;

    switch ((Format >> 20) & 63UL)
    {
        case CIK_IMG_DATA_FORMAT_8:
        case CIK_IMG_DATA_FORMAT_8_8:
        case CIK_IMG_DATA_FORMAT_8_8_8_8:
            return Number == CIK_IMG_NUM_FORMAT_UNORM || Number == CIK_IMG_NUM_FORMAT_SNORM;
        case CIK_IMG_DATA_FORMAT_16:
        case CIK_IMG_DATA_FORMAT_16_16:
        case CIK_IMG_DATA_FORMAT_16_16_16_16:
            return Number == CIK_IMG_NUM_FORMAT_UNORM || Number == CIK_IMG_NUM_FORMAT_SNORM ||
                   Number == CIK_IMG_NUM_FORMAT_FLOAT;
        case CIK_IMG_DATA_FORMAT_5_6_5:
        case CIK_IMG_DATA_FORMAT_2_10_10_10:
            return Number == CIK_IMG_NUM_FORMAT_UNORM;
        case CIK_IMG_DATA_FORMAT_10_11_11:
        case CIK_IMG_DATA_FORMAT_32:
        case CIK_IMG_DATA_FORMAT_32_32:
        case CIK_IMG_DATA_FORMAT_32_32_32_32:
            return Number == CIK_IMG_NUM_FORMAT_FLOAT;
        default:
            return FALSE;
    }
}

/* Color resolve uses a tiled 2DMS SRV and linear UAV. The private sRGB shader
 * encodes RGB explicitly into UNORM storage. The caller owns residency and layout. */
static __inline BOOLEAN
Ps4Gfx7PrepareMsaaReadDescriptors(PULONG CsTable, const ULONG *Src, const ULONG *Dst,
                                 ULONG Samples, ULONG Layer, ULONG Sample)
{
    const ULONG FormatMask = 0x3FF00000UL;
    const ULONG Float = CIK_IMG_NUM_FORMAT_FLOAT << 26;
    const ULONG TypeAndLevels = 0xF00FF000UL;
    ULONG SampleLog = Ps4Gfx7MsaaLogSamples(Samples), Width, Height, i;
    ULONG Format = Src[1] & FormatMask;
    BOOLEAN Srgb = Ps4Gfx7ResolveSrgbSource(Src);
    BOOLEAN Array = Layer != MAXULONG;
    ULONG Number = Format & (15UL << 26);
    BOOLEAN Stencil = !Array && Sample < Samples && SampleLog &&
        Format == ((CIK_IMG_DATA_FORMAT_8 << 20) | (CIK_IMG_NUM_FORMAT_UINT << 26)) &&
        ((Src[3] >> 20) & 31UL) == SampleLog - 1UL &&
        (Src[3] & 0xFFFUL) == (CIK_SQ_SEL_0 | (CIK_SQ_SEL_X << 3) |
                               (CIK_SQ_SEL_0 << 6) | (CIK_SQ_SEL_0 << 9));
    BOOLEAN Integer = Stencil || (!Array && Sample < Samples &&
        ((Src[3] >> 20) & 31UL) == 14UL && (Src[3] & 7UL) == CIK_SQ_SEL_X &&
        (Number == (CIK_IMG_NUM_FORMAT_UINT << 26) || Number == (CIK_IMG_NUM_FORMAT_SINT << 26)));
    BOOLEAN Depth16 = !Array && SampleLog && Format == (CIK_IMG_DATA_FORMAT_16 << 20) &&
        ((Src[3] >> 20) & 31UL) == SampleLog - 1UL;
    ULONG First = Src[5] & 0x1FFFUL, Last = (Src[5] >> 13) & 0x1FFFUL;
    PULONG Dims;

    if (!SampleLog || (Depth16 && Sample >= Samples))
        return FALSE;
    if ((!Srgb && !Integer && !Ps4Gfx7ResolvableImageFormat(Format)) ||
        (Dst[1] & FormatMask) != (Integer ? ((CIK_IMG_DATA_FORMAT_32_32_32_32 << 20) | Number) :
                                 Depth16 ? ((CIK_IMG_DATA_FORMAT_32 << 20) | Float) :
                                 Srgb ? CIK_IMG_DATA_FORMAT_8_8_8_8 << 20 : Format) ||
        (Srgb && ((Src[3] & 0xFFFUL) != 0xFACUL || (Dst[3] & 0xFFFUL) != 0xFACUL)) ||
        (Src[3] & TypeAndLevels) != ((Array ? 0xF0000000UL : 0xE0000000UL) | (SampleLog << 16)) ||
        (Dst[3] & TypeAndLevels) != 0x90000000UL ||
        (Src[2] & 0x0FFFFFFFUL) != (Dst[2] & 0x0FFFFFFFUL) ||
        (Array ? (Format != (CIK_IMG_DATA_FORMAT_8_8_8_8 << 20) ||
                  ((Src[3] >> 20) & 31UL) != 14UL || Last > (Src[4] & 0x1FFFUL) ||
                  First > Last || Layer > Last - First) : (Src[4] & 0x1FFFUL) != 0) ||
        (Dst[4] & 0x1FFFUL) ||
        (Src[0] == Dst[0] && (Src[1] & 255UL) == (Dst[1] & 255UL)))
        return FALSE;
    Width = (Dst[2] & 0x3FFFUL) + 1UL;
    Height = ((Dst[2] >> 14) & 0x3FFFUL) + 1UL;
    for (i = 0; i < 8UL; ++i)
    {
        CsTable[PS4_3D_CS_TBL_SRV_OFFSET / sizeof(ULONG) + i] = Src[i];
        CsTable[PS4_3D_CS_TBL_UAV_OFFSET / sizeof(ULONG) + i] = Dst[i];
    }
    Dims = CsTable + PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG);
    Dims[0] = Width;
    Dims[1] = Height;
    Dims[2] = Dims[3] = 1UL;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7PrepareResolveDescriptors(PULONG CsTable, const ULONG *Src, const ULONG *Dst, ULONG Samples)
{
    return Ps4Gfx7PrepareMsaaReadDescriptors(CsTable, Src, Dst, Samples, MAXULONG, MAXULONG);
}

static __inline BOOLEAN
Ps4Gfx7PrepareResolveDispatch(PS4_WDDM_3D_CMD *Cmd, ULONG Width, ULONG Height, ULONG Samples)
{
    if (!Width || !Height || Width > 16384UL || Height > 16384UL ||
        !Ps4Gfx7MsaaLogSamples(Samples))
        return FALSE;
    Cmd->DispatchFlags = 0UL;
    Cmd->ThreadGroupSize[0] = Cmd->ThreadGroupSize[1] = 8UL;
    Cmd->ThreadGroupSize[2] = 1UL;
    Cmd->DispatchGroups[0] = (Width + 7UL) / 8UL;
    Cmd->DispatchGroups[1] = (Height + 7UL) / 8UL;
    Cmd->DispatchGroups[2] = 1UL;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7ResolveMatchesAverage(ULONG Pixel, const ULONG *Samples, ULONG Count)
{
    ULONG Shift, i;

    for (Shift = 0; Shift < 32UL; Shift += 8UL)
    {
        ULONG Sum = 0, Scaled = ((Pixel >> Shift) & 255UL) * Count;
        for (i = 0; i < Count; ++i)
            Sum += (Samples[i] >> Shift) & 255UL;
        if ((Sum > Scaled ? Sum - Scaled : Scaled - Sum) > Count / 2UL)
            return FALSE;
    }
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7ResolvePixelWithinByte(ULONG Actual, ULONG Expected)
{
    ULONG Shift;
    for (Shift = 0; Shift < 32UL; Shift += 8UL)
    {
        ULONG A = (Actual >> Shift) & 255UL, E = (Expected >> Shift) & 255UL;
        if (A > E + 1UL || E > A + 1UL)
            return FALSE;
    }
    return TRUE;
}

static __inline ULONG
Ps4Gfx7CheckResolveRectTolerance(const volatile ULONG *Pixels, ULONG Pitch, ULONG Rows, ULONG Width,
                               ULONG Height, ULONG Expected, ULONG Guard, const ULONG *Rect,
                               BOOLEAN TolerateColor, PULONG FirstBad)
{
    ULONG i, j, Failures = 0UL;

    *FirstBad = MAXULONG;
    for (j = 0; j < Rows; ++j)
        for (i = 0; i < Pitch; ++i)
        {
            ULONG Offset = j * Pitch + i;
            ULONG Want = Guard;
            if (i < Width && j < Height)
                Want = !Rect || (i >= Rect[0] && j >= Rect[1] && i < Rect[2] && j < Rect[3]) ? Expected : 0UL;
            if (TolerateColor && i < Width && j < Height && Want == Expected ?
                !Ps4Gfx7ResolvePixelWithinByte(Pixels[Offset], Want) : Pixels[Offset] != Want)
            {
                if (!Failures)
                    *FirstBad = Offset;
                ++Failures;
            }
        }
    return Failures;
}

static __inline ULONG
Ps4Gfx7CheckResolveRect(const volatile ULONG *Pixels, ULONG Pitch, ULONG Rows, ULONG Width,
                       ULONG Height, ULONG Expected, ULONG Guard, const ULONG *Rect, PULONG FirstBad)
{
    return Ps4Gfx7CheckResolveRectTolerance(Pixels, Pitch, Rows, Width, Height, Expected, Guard, Rect, FALSE, FirstBad);
}

static __inline ULONG
Ps4Gfx7CheckMsaaStencilRect(const volatile ULONG *Pixels, ULONG Pitch, ULONG Rows, ULONG Width,
                           ULONG Height, ULONG Clear, ULONG Ref, ULONG Guard, const ULONG *Rect)
{
    ULONG X, Y, Errors = 0UL;
    for (Y = 0UL; Y < Rows; ++Y)
    for (X = 0UL; X < Pitch; ++X, Pixels += 4)
    {
        ULONG Pad = X >= Width || Y >= Height ? Guard : 0UL;
        ULONG Value = Pad ? Guard :
            X >= Rect[0] && X < Rect[2] && Y >= Rect[1] && Y < Rect[3] ? Ref : Clear;
        Errors += Pixels[0] != Pad || Pixels[1] != Value || Pixels[2] != Pad || Pixels[3] != Pad;
    }
    return Errors;
}

static __inline ULONG
Ps4Gfx7CheckResolvePixels(const volatile ULONG *Pixels, ULONG Pitch, ULONG Rows, ULONG Width,
                         ULONG Height, ULONG Expected, ULONG Guard, PULONG FirstBad)
{
    return Ps4Gfx7CheckResolveRect(Pixels, Pitch, Rows, Width, Height, Expected, Guard, NULL, FirstBad);
}

/* Standalone GS with ring descriptors supplied by the caller. GsVertexDwords
 * packs the vertex size of each output stream. */
static __inline BOOLEAN
Ps4Gfx7EmitGeometryState(PPS4_IB_BUILDER Ib, const PS4_GFX7_STAGE *Es, const PS4_GFX7_STAGE *Gs,
                        const PS4_GFX7_STAGE *CopyVs, ULONG EsItemDwords, ULONG GsVertexDwords,
                        ULONG MaxVerts, ULONG Instances, ULONG OutputPrim)
{
    const ULONG RingDwords = Ps4WddmGsRingDwords(GsVertexDwords);
    ULONG CutMode, i, Offset = 0UL;
    if (!Ps4Gfx7StageAddressValid(Es) || !Ps4Gfx7StageAddressValid(Gs) ||
        !Ps4Gfx7StageAddressValid(CopyVs) || !EsItemDwords || EsItemDwords > 0x7FFFUL ||
        !RingDwords || !MaxVerts || MaxVerts > 1024UL || RingDwords > 0x7FFFUL / MaxVerts ||
        !Instances || Instances > 32UL || OutputPrim > 2UL)
        return FALSE;
    CutMode = MaxVerts <= 128UL ? 3UL : MaxVerts <= 256UL ? 2UL : MaxVerts <= 512UL ? 1UL : 0UL;
    Ps4Gfx7EmitStage(Ib, 0x2CC8UL, Es);
    Ps4Gfx7EmitStage(Ib, 0x2C88UL, Gs);
    Ps4Gfx7EmitStage(Ib, 0x2C48UL, CopyVs);
    /* CIK scenario G, off-chip; RadeonSI enables both write optimizations. */
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_GS_MODE, 3UL | (CutMode << 4) | (3UL << 19));
    Ps4IbSetContextRegSeq(Ib, 0xA298UL, 3UL); /* VGT_GSVS_RING_OFFSET_1..3 */
    for (i = 0UL; i < 3UL; ++i)
    {
        Offset += Ps4WddmGsStreamDwords(GsVertexDwords, i) * MaxVerts;
        Ps4IbWrite(Ib, Offset);
    }
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_ESGS_RING_ITEMSIZE, 2UL);
    Ps4IbWrite(Ib, EsItemDwords);
    Ps4IbWrite(Ib, RingDwords * MaxVerts);
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_GS_OUT_PRIM_TYPE, OutputPrim);
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_GS_MAX_VERT_OUT, MaxVerts);
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_GS_VERT_ITEMSIZE, 4UL);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Ps4WddmGsStreamDwords(GsVertexDwords, i));
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_GS_INSTANCE_CNT, (Instances << 2) | 1UL);
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_SHADER_STAGES_EN, (2UL << 3) | (1UL << 5) | (2UL << 6));
    return !Ib->Overflow;
}

/* Ring base addresses are supplied to ES/GS/copy VS through shader descriptors.
 * The allocator supplies hardware ring-size encodings and quiesces old users. */
static __inline BOOLEAN
Ps4Gfx7EmitGeometryRingSizes(PPS4_IB_BUILDER Ib, ULONG EsGsSize, ULONG GsVsSize)
{
    if (!EsGsSize || !GsVsSize)
        return FALSE;
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x40FUL); /* VS_PARTIAL_FLUSH before VGT_FLUSH */
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x24UL); /* VGT_FLUSH resets ring pointers. */
    Ps4IbSetUconfigReg(Ib, 0xC240UL, EsGsSize);
    Ps4IbSetUconfigReg(Ib, 0xC241UL, GsVsSize);
    return !Ib->Overflow;
}

typedef struct _PS4_GFX7_POINT_GS_RINGS
{
    ULONG EsGsBytes, GsVsBytes;
    ULONG EsGsRead[4], EsGsWrite[4], GsVsRead[4], GsVsWrite[4];
} PS4_GFX7_POINT_GS_RINGS;

static __inline BOOLEAN
Ps4Gfx7GeometryGsRingSizes(ULONG ShaderEngines, ULONG InputVertices,
                          ULONG EsItemDwords, ULONG GsVertexDwords,
                          ULONG MaxVerts, PULONG EsGsBytes, PULONG GsVsBytes)
{
    ULONG Total;

    return ShaderEngines == PS4_GFX7_POINT_GS_SHADER_ENGINES &&
           Ps4WddmGeometryGsRingSizes(InputVertices, EsItemDwords, GsVertexDwords,
                                      MaxVerts, EsGsBytes, GsVsBytes, &Total);
}

static __inline BOOLEAN
Ps4Gfx7PointGsRingSizes(ULONG ShaderEngines, ULONG EsItemDwords, ULONG GsVertexDwords,
                       ULONG MaxVerts, PULONG EsGsBytes, PULONG GsVsBytes)
{
    return Ps4Gfx7GeometryGsRingSizes(ShaderEngines, 1UL, EsItemDwords,
                                      GsVertexDwords, MaxVerts, EsGsBytes, GsVsBytes);
}

static __inline BOOLEAN
Ps4Gfx7BuildGeometryGsRings(ULONG ShaderEngines, ULONG InputVertices,
                           ULONG EsItemDwords, ULONG GsVertexDwords,
                           ULONG MaxVerts, ULONGLONG Base, ULONGLONG Bytes,
                           PS4_GFX7_POINT_GS_RINGS *Rings)
{
    const ULONGLONG Limit = 1ULL << 40;
    PS4_GFX7_POINT_GS_RINGS Out;
    ULONGLONG GsBase, Size;

    if (!Ps4Gfx7GeometryGsRingSizes(ShaderEngines, InputVertices, EsItemDwords,
                                    GsVertexDwords, MaxVerts,
                                    &Out.EsGsBytes, &Out.GsVsBytes))
        return FALSE;
    Size = (ULONGLONG)Out.EsGsBytes + Out.GsVsBytes;
    if (!Base || (Base & (256UL * ShaderEngines - 1UL)) ||
        Base >= Limit || Bytes > Limit - Base || Size > Bytes)
        return FALSE;
    GsBase = Base + Out.EsGsBytes;

    Ps4Gfx3dBuildBufDesc(Base, Out.EsGsBytes, TRUE, Out.EsGsRead);
    Ps4Gfx3dBuildBufDesc(Base, Out.EsGsBytes, TRUE, Out.EsGsWrite);
    Ps4Gfx3dBuildBufDesc(GsBase, Out.GsVsBytes, TRUE, Out.GsVsRead);
    Ps4Gfx3dBuildBufDesc(GsBase, 64UL, TRUE, Out.GsVsWrite);
    Out.EsGsWrite[1] |= 1UL << 31;
    /* The GS derives the descriptors of the other streams from stream 0. */
    Out.GsVsWrite[1] |= (1UL << 31) |
        (Ps4WddmGsStreamDwords(GsVertexDwords, 0UL) * MaxVerts * (ULONG)sizeof(ULONG) << 16);
    /* The writers use 4-byte elements and add the lane ID. ESGS swizzles 64, GSVS 16. */
    Out.EsGsWrite[3] |= (1UL << 19) | (3UL << 21) | (1UL << 23);
    Out.GsVsWrite[3] |= (1UL << 19) | (1UL << 21) | (1UL << 23);
    *Rings = Out;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7BuildPointGsRings(ULONG ShaderEngines, ULONG EsItemDwords, ULONG GsVertexDwords,
                        ULONG MaxVerts, ULONGLONG Base, ULONGLONG Bytes,
                        PS4_GFX7_POINT_GS_RINGS *Rings)
{
    return Ps4Gfx7BuildGeometryGsRings(ShaderEngines, 1UL, EsItemDwords,
                                       GsVertexDwords, MaxVerts, Base, Bytes, Rings);
}

/* Caller owns the resident ring backing and the descriptor tables. GsTable is
 * required exactly when the GS declares user SGPRs for it, VsTable when the copy
 * VS has stream output. */
static __inline BOOLEAN
Ps4Gfx7EmitGeometryGsPipeline(PPS4_IB_BUILDER Ib, const PS4_GFX7_STAGE *Es,
                             const PS4_GFX7_STAGE *Gs, const PS4_GFX7_STAGE *CopyVs,
                             ULONG InputVertices, ULONG EsItemDwords,
                             ULONG GsVertexDwords, ULONG MaxVerts, ULONG Instances,
                             ULONG OutputPrim,
                             ULONGLONG RingBase, ULONGLONG RingBytes,
                             ULONGLONG GsTable, ULONGLONG VsTable, PULONG EsRingDescriptor)
{
    PS4_GFX7_POINT_GS_RINGS Rings;
    ULONG i;
    BOOLEAN UsesTable = ((Gs->Rsrc2 >> 1) & 0x1FUL) == PS4_3D_GS_TABLE_USER_SGPRS;
    BOOLEAN StreamOutput = Ps4WddmGsCopyVsStreamOutput(CopyVs->Rsrc2) == 1;

    if (!Ps4Gfx7StageAddressValid(Es) || !Ps4Gfx7StageAddressValid(Gs) ||
        !Ps4Gfx7StageAddressValid(CopyVs) || !EsRingDescriptor ||
        UsesTable != (GsTable != 0ULL) || (GsTable & 15ULL) != 0ULL ||
        (StreamOutput && (!VsTable || (VsTable & 15ULL) != 0ULL)) ||
        !Ps4Gfx7BuildGeometryGsRings(2UL, InputVertices, EsItemDwords,
                                     GsVertexDwords, MaxVerts, RingBase,
                                     RingBytes, &Rings) ||
        !Ps4Gfx7EmitGeometryRingSizes(Ib, Rings.EsGsBytes / 256UL, Rings.GsVsBytes / 256UL) ||
        !Ps4Gfx7EmitGeometryState(Ib, Es, Gs, CopyVs, EsItemDwords, GsVertexDwords,
                                 MaxVerts, Instances, OutputPrim))
        return FALSE;

    /* GS s[0:3] ESGS read; s[4:7] GSVS write; s[8:9] descriptor table. */
    Ps4IbSetShRegSeq(Ib, 0x2C8CUL, UsesTable ? 10UL : 8UL, FALSE);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Rings.EsGsRead[i]);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Rings.GsVsWrite[i]);
    if (UsesTable)
    {
        Ps4IbWrite(Ib, (ULONG)GsTable);
        Ps4IbWrite(Ib, (ULONG)(GsTable >> 32));
    }
    /* Copy VS s[0:3] GSVS read; s[4:5] stream-output descriptor table. */
    Ps4IbSetShRegSeq(Ib, 0x2C4CUL, StreamOutput ? 6UL : 4UL, FALSE);
    for (i = 0UL; i < 4UL; ++i)
        Ps4IbWrite(Ib, Rings.GsVsRead[i]);
    if (StreamOutput)
    {
        Ps4IbWrite(Ib, (ULONG)VsTable);
        Ps4IbWrite(Ib, (ULONG)(VsTable >> 32));
    }
    if (Ib->Overflow)
        return FALSE;

    for (i = 0UL; i < 4UL; ++i)
        EsRingDescriptor[i] = Rings.EsGsWrite[i];
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7EmitPointGsPipeline(PPS4_IB_BUILDER Ib, const PS4_GFX7_STAGE *Es,
                          const PS4_GFX7_STAGE *Gs, const PS4_GFX7_STAGE *CopyVs,
                          ULONG EsItemDwords, ULONG GsVertexDwords, ULONG MaxVerts,
                          ULONG OutputPrim,
                          ULONGLONG RingBase, ULONGLONG RingBytes,
                          PULONG EsRingDescriptor)
{
    return Ps4Gfx7EmitGeometryGsPipeline(
        Ib, Es, Gs, CopyVs, 1UL, EsItemDwords, GsVertexDwords, MaxVerts,
        1UL, OutputPrim, RingBase, RingBytes, 0ULL, 0ULL, EsRingDescriptor);
}

typedef struct _PS4_GFX7_SO_BUFFER
{
    ULONG SizeDwords;
    ULONG StrideDwords;
    ULONG Stream;
} PS4_GFX7_SO_BUFFER;

static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputSync(PPS4_IB_BUILDER Ib)
{
    Ps4IbSetUconfigReg(Ib, 0xC03FUL, 0UL); /* CP_STRMOUT_CNTL */
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL)); /* EVENT_WRITE(SO_VGTSTREAMOUT_FLUSH) */
    Ps4IbWrite(Ib, 0x1FUL);
    Ps4IbWrite(Ib, PM4_PACKET3(0x3CUL, 5UL)); /* WAIT_REG_MEM */
    Ps4IbWrite(Ib, 3UL);                    /* Equal, register, ME */
    Ps4IbWrite(Ib, 0xC03FUL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 1UL);                    /* OFFSET_UPDATE_DONE */
    Ps4IbWrite(Ib, 1UL);
    Ps4IbWrite(Ib, 4UL);
    return !Ib->Overflow;
}

static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputState(PPS4_IB_BUILDER Ib, const PS4_GFX7_SO_BUFFER *Buffers, ULONG RasterMask)
{
    ULONG i, Streams = 0UL, Binding = 0UL;

    if (RasterMask > 15UL || (RasterMask & (RasterMask - 1UL)) != 0UL)
        return FALSE;
    for (i = 0; i < 4UL; ++i)
    {
        const PS4_GFX7_SO_BUFFER *B = &Buffers[i];
        if (!B->SizeDwords)
            continue;
        if (!B->StrideDwords || B->StrideDwords > 0x3FFUL || B->StrideDwords > B->SizeDwords || B->Stream >= 4UL)
            return FALSE;
        Streams |= 1UL << B->Stream;
        Binding |= 1UL << (4UL * B->Stream + i);
    }
    for (i = 0; i < 4UL; ++i)
    {
        Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_STRMOUT_BUFFER_SIZE_0 + 4UL * i, 2UL);
        Ps4IbWrite(Ib, Buffers[i].SizeDwords);
        Ps4IbWrite(Ib, Buffers[i].SizeDwords ? Buffers[i].StrideDwords : 0UL);
    }
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_STRMOUT_CONFIG, 2UL);
    Ps4IbWrite(Ib, (1UL << 31) | (RasterMask << 8) | Streams);
    Ps4IbWrite(Ib, Binding);
    return !Ib->Overflow;
}

/* CIK STRMOUT_BUFFER_UPDATE: from a packet offset, from memory, or save
 * the current filled size to memory. The caller serializes the VGT first. */
static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputOffset(PPS4_IB_BUILDER Ib, ULONG Slot, ULONG OffsetDwords,
                             ULONGLONG CounterMc, BOOLEAN Save)
{
    ULONG Control;
    if (Slot >= 4UL || OffsetDwords > MAXULONG / sizeof(ULONG) || (Save && !CounterMc) ||
        (CounterMc && ((CounterMc & 3ULL) || CounterMc >= (1ULL << 40) || OffsetDwords)))
        return FALSE;
    /* CIK offset data type matches RadeonSI for register, memory, and packet updates. */
    Control = (Slot << 8) | (1UL << 7) | (Save ? 7UL : CounterMc ? 4UL : 0UL);
    Ps4IbWrite(Ib, PM4_PACKET3(0x34UL, 4UL));
    Ps4IbWrite(Ib, Control);
    Ps4IbWrite(Ib, Save ? (ULONG)CounterMc : 0UL);
    Ps4IbWrite(Ib, Save ? (ULONG)(CounterMc >> 32) : 0UL);
    /* With DATA_TYPE=1 the immediate operand is in DWORDs; memory holds bytes. */
    Ps4IbWrite(Ib, Save ? 0UL : CounterMc ? (ULONG)CounterMc : OffsetDwords);
    Ps4IbWrite(Ib, !Save && CounterMc ? (ULONG)(CounterMc >> 32) : 0UL);
    return !Ib->Overflow;
}

#define PS4_GFX7_SO_COUNTER_PROBE_DWORDS 4UL

/* Save the immediate offset to [1], replace it with the distinct input [0]
 * and observe it in [2], then resume from [1] and observe the result in [3]. */
static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputCounterProbe(PPS4_IB_BUILDER Ib, ULONG Slot, ULONGLONG BaseMc, ULONG OffsetDwords)
{
    ULONG Reg;

    if (Slot >= 4UL || !BaseMc || (BaseMc & 3ULL) ||
        BaseMc > (1ULL << 40) - PS4_GFX7_SO_COUNTER_PROBE_DWORDS * sizeof(ULONG) ||
        OffsetDwords >= 64UL)
        return FALSE;
    Reg = PS4_GFX7_REG_STRMOUT_BUFFER_SIZE_0 + 4UL * Slot;
    if (!Ps4Gfx7EmitStreamOutputSync(Ib))
        return FALSE;
    Ps4IbSetContextRegSeq(Ib, Reg, 2UL);
    Ps4IbWrite(Ib, 64UL);
    Ps4IbWrite(Ib, 4UL);
    if (!Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, OffsetDwords, 0ULL, FALSE) ||
        !Ps4Gfx7EmitStreamOutputSync(Ib) ||
        !Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, 0UL, BaseMc + sizeof(ULONG), TRUE) ||
        !Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, 0UL, BaseMc, FALSE) ||
        !Ps4Gfx7EmitStreamOutputSync(Ib) ||
        !Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, 0UL, BaseMc + 2UL * sizeof(ULONG), TRUE) ||
        !Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, 0UL, BaseMc + sizeof(ULONG), FALSE) ||
        !Ps4Gfx7EmitStreamOutputSync(Ib) ||
        !Ps4Gfx7EmitStreamOutputOffset(Ib, Slot, 0UL, BaseMc + 3UL * sizeof(ULONG), TRUE))
        return FALSE;
    Ps4IbSetContextRegSeq(Ib, Reg, 2UL);
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 0UL);
    return !Ib->Overflow;
}

/* VGT divides filled size minus offset by the stride, so all three share the
 * byte unit in which Ps4Gfx7EmitStreamOutputOffset saves the filled size. The
 * caller has synchronized the counter and bound its associated vertex data. */
static __inline BOOLEAN
Ps4Gfx7EmitDrawAuto(PPS4_IB_BUILDER Ib, ULONGLONG CounterMc, ULONG OffsetBytes, ULONG StrideBytes)
{
    if (!CounterMc || CounterMc >= (1ULL << 40) || (CounterMc & 3ULL) || (OffsetBytes & 3UL) ||
        !StrideBytes || (StrideBytes & 3UL) || StrideBytes > PS4_3D_DRAW_AUTO_MAX_STRIDE)
        return FALSE;

    Ps4IbSetContextReg(Ib, 0xA2CAUL, OffsetBytes); /* VGT_STRMOUT_DRAW_OPAQUE_OFFSET */
    Ps4IbSetContextReg(Ib, 0xA2CCUL, StrideBytes); /* VGT_STRMOUT_DRAW_OPAQUE_VERTEX_STRIDE */
    Ps4IbWrite(Ib, PM4_PACKET3(0x40UL, 4UL)); /* COPY_DATA */
    Ps4IbWrite(Ib, 1UL | (1UL << 20));       /* memory -> register, WR_CONFIRM */
    Ps4IbWrite(Ib, (ULONG)CounterMc);
    Ps4IbWrite(Ib, (ULONG)(CounterMc >> 32));
    Ps4IbWrite(Ib, 0xA2CBUL);               /* VGT_STRMOUT_DRAW_OPAQUE_BUFFER_FILLED_SIZE */
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, PM4_PACKET3(0x2DUL, 1UL)); /* DRAW_INDEX_AUTO */
    Ps4IbWrite(Ib, 0UL);
    Ps4IbWrite(Ib, 2UL | (1UL << 6));         /* AUTO_INDEX | USE_OPAQUE */
    return !Ib->Overflow;
}

/* Private VS probes: point list with no raster stream. */
#define PS4_GFX7_SO_PROBE_WORDS 16UL
#define PS4_GFX7_SO_PROBE_START 2UL
#define PS4_GFX7_SO_PROBE_RSRC2 ((16UL << 1) | (1UL << 8) | (1UL << 12))

static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputBegin(PPS4_IB_BUILDER Ib, const PS4_GFX7_SO_BUFFER Buffers[4],
                             const ULONG StartDwords[4], const ULONGLONG RestoreMc[4],
                             ULONG RasterMask)
{
    ULONG i;
    if (!Buffers || !StartDwords || !RestoreMc ||
        !Ps4Gfx7EmitStreamOutputSync(Ib) ||
        !Ps4Gfx7EmitStreamOutputState(Ib, Buffers, RasterMask))
        return FALSE;
    for (i = 0; i < 4UL; ++i)
        if (Buffers[i].SizeDwords &&
            !Ps4Gfx7EmitStreamOutputOffset(Ib, i, StartDwords[i], RestoreMc[i], FALSE))
            return FALSE;
    return TRUE;
}

static __inline BOOLEAN
Ps4Gfx7EmitStreamOutputEnd(PPS4_IB_BUILDER Ib, const PS4_GFX7_SO_BUFFER Buffers[4],
                           const ULONGLONG SaveMc[4])
{
    static const PS4_GFX7_SO_BUFFER Disabled[4] = {{0}};
    ULONG i;

    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x40FUL);
    if (!SaveMc || !Ps4Gfx7EmitStreamOutputSync(Ib))
        return FALSE;
    for (i = 0; i < 4UL; ++i)
        if (Buffers[i].SizeDwords &&
            !Ps4Gfx7EmitStreamOutputOffset(Ib, i, 0UL, SaveMc[i], TRUE))
            return FALSE;
    return Ps4Gfx7EmitStreamOutputState(Ib, Disabled, 1UL);
}

static __inline BOOLEAN
Ps4Gfx7EmitVsSoSlotsDraw(PPS4_IB_BUILDER Ib, ULONG Count,
                         const PS4_GFX7_SO_BUFFER Buffers[4],
                         const ULONG StartDwords[4],
                         const ULONGLONG RestoreMc[4],
                         const ULONGLONG SaveMc[4])
{
    ULONG i;
    BOOLEAN Active = FALSE;

    if (!Count || !Buffers || !StartDwords || !RestoreMc || !SaveMc)
        return FALSE;
    for (i = 0; i < 4UL; ++i)
    {
        if (!Buffers[i].SizeDwords)
        {
            if (StartDwords[i] || RestoreMc[i] || SaveMc[i])
                return FALSE;
            continue;
        }
        Active = TRUE;
        if (!Buffers[i].StrideDwords || Buffers[i].StrideDwords > 0x3FFUL ||
            Buffers[i].StrideDwords > Buffers[i].SizeDwords ||
            Buffers[i].SizeDwords > MAXULONG / sizeof(ULONG) ||
            StartDwords[i] > Buffers[i].SizeDwords ||
            !SaveMc[i] || (SaveMc[i] & 3ULL) || SaveMc[i] >= (1ULL << 40) ||
            (RestoreMc[i] && (StartDwords[i] || (RestoreMc[i] & 3ULL) ||
                              RestoreMc[i] >= (1ULL << 40))))
            return FALSE;
    }
    if (!Active ||
            !Ps4Gfx7EmitStreamOutputBegin(Ib, Buffers, StartDwords, RestoreMc, 0UL))
            return FALSE;

    Ps4IbWrite(Ib, PM4_PACKET3(0x2DUL, 1UL));
    Ps4IbWrite(Ib, Count);
    Ps4IbWrite(Ib, 2UL);
    return Ps4Gfx7EmitStreamOutputEnd(Ib, Buffers, SaveMc);
}

static __inline BOOLEAN
Ps4Gfx7EmitVsSoDraw(PPS4_IB_BUILDER Ib, ULONG Count, ULONG SizeDwords, ULONG StrideDwords,
                   ULONG StartDwords, ULONGLONG RestoreMc, ULONGLONG SaveMc)
{
    const PS4_GFX7_SO_BUFFER Buffers[4] = {{SizeDwords, StrideDwords, 0UL}};
    const ULONG Starts[4] = {StartDwords, 0UL, 0UL, 0UL};
    const ULONGLONG Restores[4] = {RestoreMc, 0ULL, 0ULL, 0ULL};
    const ULONGLONG Saves[4] = {SaveMc, 0ULL, 0ULL, 0ULL};

    return Ps4Gfx7EmitVsSoSlotsDraw(Ib, Count, Buffers, Starts, Restores, Saves);
}

static __inline BOOLEAN
Ps4Gfx7EmitVsSoProbeDraw(PPS4_IB_BUILDER Ib, ULONG Count, ULONG SizeDwords, ULONG StrideDwords,
                        ULONGLONG RestoreMc, ULONGLONG SaveMc)
{
    if (SizeDwords <= PS4_GFX7_SO_PROBE_START || !StrideDwords ||
        Count > (SizeDwords - PS4_GFX7_SO_PROBE_START) / StrideDwords || (RestoreMc && RestoreMc == SaveMc))
        return FALSE;
    return Ps4Gfx7EmitVsSoDraw(Ib, Count, SizeDwords, StrideDwords,
                              RestoreMc ? 0UL : PS4_GFX7_SO_PROBE_START, RestoreMc, SaveMc);
}

static __inline BOOLEAN
Ps4Gfx7ReadZpassCount(const volatile PS4_3D_OCCLUSION_RESULT *Result, PULONGLONG Samples)
{
    ULONG Rb;
    BOOLEAN Valid = FALSE;
    ULONGLONG Total = 0ULL;

    for (Rb = 0; Rb < PS4_3D_OCCLUSION_MAX_RBS; ++Rb)
    {
        ULONGLONG Before = Result->Counters[Rb][0], After = Result->Counters[Rb][1];
        if (!Before && !After)
            continue;
        if (!(Before & After & PS4_3D_OCCLUSION_VALID))
            return FALSE;
        Total += (After - Before) & (PS4_3D_OCCLUSION_VALID - 1ULL);
        Valid = TRUE;
    }
    if (Valid)
        *Samples = Total;
    return Valid;
}

/* LS/dynamic HS/DS without GS, for CIK other than Hawaii. The caller must
 * provide linked shaders, LDS/ring state and the dynamic HS factor ABI. */
/* Geometry makes the DS the hardware ES. The caller has then emitted the GS and its copy
 * VS with Ps4Gfx7EmitGeometryState, whose stage enables this replaces. */
static __inline BOOLEAN
Ps4Gfx7EmitTessellationState(PPS4_IB_BUILDER Ib, const PS4_GFX7_STAGE *Ls, const PS4_GFX7_STAGE *Hs,
                            const PS4_GFX7_STAGE *Ds, ULONG Patches, ULONG InputCp, ULONG OutputCp,
                            ULONG Domain, ULONG Partition, ULONG Topology, BOOLEAN Geometry)
{
    if (!Ps4Gfx7StageAddressValid(Ls) || !Ps4Gfx7StageAddressValid(Hs) ||
        !Ps4Gfx7StageAddressValid(Ds) || !Patches || Patches > 64UL ||
        !InputCp || InputCp > 32UL || !OutputCp || OutputCp > 32UL ||
        Domain > 2UL || Partition > 3UL || Topology > 3UL ||
        (Domain == 0UL ? Topology > 1UL : Topology == 1UL))
        return FALSE;
    Ps4IbSetShRegSeq(Ib, PS4_GFX7_REG_PGM_LO_LS, 2UL, FALSE);
    Ps4IbWrite(Ib, (ULONG)(Ls->Address >> 8));
    Ps4IbWrite(Ib, (ULONG)(Ls->Address >> 40));
    /* CIK requires two RSRC2_LS writes separated by another LS write. */
    Ps4IbSetShReg(Ib, PS4_GFX7_REG_PGM_RSRC2_LS, Ls->Rsrc2, FALSE);
    Ps4IbSetShRegSeq(Ib, PS4_GFX7_REG_PGM_RSRC1_LS, 2UL, FALSE);
    Ps4IbWrite(Ib, Ls->Rsrc1);
    Ps4IbWrite(Ib, Ls->Rsrc2);
    Ps4Gfx7EmitStage(Ib, 0x2D08UL, Hs);
    Ps4Gfx7EmitStage(Ib, Geometry ? 0x2CC8UL : 0x2C48UL, Ds);
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_UCONFIG_REG, 1UL));
    Ps4IbWrite(Ib, (0xC242UL - PM4_SET_UCONFIG_REG_START) | (1UL << 28));
    Ps4IbWrite(Ib, 9UL); /* CIK indexed VGT_PRIMITIVE_TYPE: PATCH */
    Ps4IbSetContextRegSeq(Ib, PS4_GFX7_REG_HOS_MAX_TESS_LEVEL, 2UL);
    Ps4IbWrite(Ib, 0x42800000UL); /* 64.0f */
    Ps4IbWrite(Ib, 0x3F800000UL); /* 1.0f */
    Ps4IbWrite(Ib, PM4_PACKET3(PM4_SET_CONTEXT_REG, 1UL));
    Ps4IbWrite(Ib, (PS4_GFX7_REG_LS_HS_CONFIG - PM4_SET_CONTEXT_REG_START) | (2UL << 28));
    Ps4IbWrite(Ib, Patches | (InputCp << 8) | (OutputCp << 14));
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_TF_PARAM, Domain | (Partition << 2) | (Topology << 5));
    /* LS_EN, HS_EN and DYNAMIC_HS. The DS is VS_STAGE_DS, or ES_STAGE_DS in front of GS_EN
     * and VS_STAGE_COPY_SHADER. */
    Ps4IbSetContextReg(Ib, PS4_GFX7_REG_SHADER_STAGES_EN,
                       1UL | (1UL << 2) | (1UL << 8) |
                       (Geometry ? (1UL << 3) | (1UL << 5) | (2UL << 6) : 1UL << 6));
    return !Ib->Overflow;
}

/* The caller owns the resident backing for the factor ring and the associated
 * off-chip patch region, and serializes reuse of those allocations. */
static __inline BOOLEAN
Ps4Gfx7EmitTessellationRings(PPS4_IB_BUILDER Ib, ULONGLONG FactorMc, ULONG FactorSizeDwords,
                            ULONG OffchipParam)
{
    if (!FactorMc || (FactorMc & 255ULL) || !FactorSizeDwords || FactorSizeDwords > 0xFFFFUL ||
        FactorMc > (1ULL << 40) - 4ULL * FactorSizeDwords || (OffchipParam & ~0x7FFUL))
        return FALSE;
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x40FUL); /* VS_PARTIAL_FLUSH, event index 4 */
    Ps4IbWrite(Ib, PM4_PACKET3(0x46UL, 0UL));
    Ps4IbWrite(Ib, 0x24UL);  /* VGT_FLUSH, event index 0 */
    Ps4IbSetUconfigReg(Ib, 0xC24EUL, FactorSizeDwords);
    Ps4IbSetUconfigReg(Ib, 0xC24FUL, OffchipParam);
    Ps4IbSetUconfigReg(Ib, 0xC250UL, (ULONG)(FactorMc >> 8));
    return !Ib->Overflow;
}
