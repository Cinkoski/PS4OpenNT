/*
 * PROJECT:     LiberNT PlayStation 4 GPU Display Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Table of the addresses in a P43D record: which layouts have them, who
 *              accesses them and how many bytes are behind them
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 *
 * Include it after ps4_gfx3d.h, which declares the layout helpers of the span functions.
 */

#pragma once

/* What Ps4Get3dRecordFacts tells about a record. The rows of Ps43dSlotRows depend on it. */
#define PS4_3D_FACT_DRAW_AUTO           (1UL << 0)
#define PS4_3D_FACT_TESS                (1UL << 1)
#define PS4_3D_FACT_SO                  (1UL << 2)  /* Any stream output, together with one of the next three. */
#define PS4_3D_FACT_SO_ONE              (1UL << 3)  /* So */
#define PS4_3D_FACT_SO_SLOTS            (1UL << 4)  /* SoSlots */
#define PS4_3D_FACT_SO_STREAMS          (1UL << 5)  /* GsSo.Targets */
#define PS4_3D_FACT_SO_GS               (1UL << 6)  /* GsSo.Geometry */
#define PS4_3D_FACT_POINT_GS            (1UL << 7)
#define PS4_3D_FACT_MRT                 (1UL << 8)
#define PS4_3D_FACT_CS_COUNTERS         (1UL << 9)
#define PS4_3D_FACT_VS_SRVS             (1UL << 10)
#define PS4_3D_FACT_PREDICATE           (1UL << 11) /* Of a draw or dispatch, at PredicateAddress. */
#define PS4_3D_FACT_RESOURCE_PREDICATE  (1UL << 12) /* Of a copy, clear or blit, at ResourcePredicateAddress. */
#define PS4_3D_FACT_PIPELINE_STATS      (1UL << 13)
#define PS4_3D_FACT_EXTENDED_VBS        (1UL << 14)
#define PS4_3D_FACT_FIXED               (1UL << 15) /* The operation takes only PS4_3D_SLOT_FIXED rows. */
#define PS4_3D_FACT_NO_SRC              (1UL << 16)
#define PS4_3D_FACT_NO_RTV              (1UL << 17)
#define PS4_3D_FACT_NO_DSV              (1UL << 18)
#define PS4_3D_FACT_NO_PS               (1UL << 19)
#define PS4_3D_FACT_NO_INDEX            (1UL << 20)
#define PS4_3D_FACT_NO_INDIRECT         (1UL << 21)

#define PS4_3D_SLOT_WRITE       0x01U   /* The GPU writes there. */
#define PS4_3D_SLOT_DSV         0x02U   /* Together with WRITE: the depth target, which a draw may only read. */
#define PS4_3D_SLOT_FIXED       0x04U   /* Also an address of the PS4_3D_FACT_FIXED operations. */
#define PS4_3D_SLOT_TESS        0x08U   /* The offset is relative to Ps4WddmTessOffset. */
#define PS4_3D_SLOT_MASKED      0x10U   /* Only if CsCounters.Mask has the bit of the entry. */
#define PS4_3D_SLOT_UNCLEARED   0x20U   /* Ps4Zero3dCmdAddresses leaves it. */

/* Field is the address in the record, and with it the binding that starts with this address. */
typedef BOOLEAN
PS4_3D_SPAN_FUNCTION(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span);

typedef struct _PS4_3D_SLOT_ROW
{
    ULONG Offset;           /* Of the first address. */
    ULONG Stride;
    ULONG Count;
    ULONG Need;             /* The record has the addresses with all of these facts */
    ULONG Not;              /* and none of these. */
    ULONG NotPatched;       /* With one of these, they are only cleared. */
    ULONG Flags;            /* PS4_3D_SLOT_* */
    ULONG EnabledDelta;     /* From an address to the ULONG that enables it, or 0. */
    ULONG AlignMask;        /* Bits that an allocation offset must not have. */
    ULONG Bytes;            /* The span, if Span is NULL. */
    PS4_3D_SPAN_FUNCTION *Span;
} PS4_3D_SLOT_ROW;

typedef struct _PS4_3D_PATCH_SLOT
{
    const PS4_3D_SLOT_ROW *Row;
    const VOID *Field;
} PS4_3D_PATCH_SLOT;

/* Entry i of a row is a binding, a target or a plain address; each starts with the address. */
C_ASSERT(FIELD_OFFSET(PS4_3D_SHADER_BINDING, CodeAddress) == 0);
C_ASSERT(FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address) == 0);
C_ASSERT(FIELD_OFFSET(PS4_3D_SRV_BINDING, Address) == 0);
C_ASSERT(FIELD_OFFSET(PS4_3D_RTV_BINDING, Address) == 0);

static BOOLEAN
Ps4SafeMulU64(
    _In_ ULONGLONG A,
    _In_ ULONGLONG B,
    _Out_ PULONGLONG Out)
{
    if (A != 0ULL && B > MAXULONGLONG / A)
        return FALSE;
    *Out = A * B;
    return TRUE;
}

static BOOLEAN
Ps4SafeAddU64(
    _In_ ULONGLONG A,
    _In_ ULONGLONG B,
    _Out_ PULONGLONG Out)
{
    if (A > MAXULONGLONG - B)
        return FALSE;
    *Out = A + B;
    return TRUE;
}

static BOOLEAN
Ps4SafeAlignUpU64(
    _In_ ULONGLONG Value,
    _In_ ULONGLONG Align,
    _Out_ PULONGLONG Out)
{
    ULONGLONG Sum;

    if (!Ps4SafeAddU64(Value, Align - 1ULL, &Sum))
        return FALSE;
    *Out = Sum & ~(Align - 1ULL);
    return TRUE;
}

static BOOLEAN
Ps4RtvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Field);
    UNREFERENCED_PARAMETER(AllocationOffset);

    if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;

        if (!Ps4Gfx7Rgba8TargetLayout(Cmd, &Layout))
            return FALSE;
        *Span = Layout.AllocationBytes;
        return TRUE;
    }
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        if (!Ps4Gfx3dMrtColorSpan(Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight, Cmd->RtvPitchBytes, Span))
            return FALSE;
    }
    else if (!Ps4SafeMulU64((ULONGLONG)Cmd->RtvPitchBytes, (ULONGLONG)Cmd->RtvHeight, Span))
        return FALSE;
    return Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Cmd->RtvPitchBytes, Cmd->RtvHeight, FALSE), Span) != 0;
}

/* Color targets 1..7. */
static BOOLEAN
Ps4MrtSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    const PS4_3D_RTV_BINDING *Rtv = (const PS4_3D_RTV_BINDING *)Field;

    UNREFERENCED_PARAMETER(AllocationOffset);

    if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT Layout;

        if (!Ps4Gfx7MsaaTargetLayout(Cmd, Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, &Layout))
            return FALSE;
        *Span = Layout.AllocationBytes;
        return TRUE;
    }
    return Ps4Gfx3dMrtColorSpan(Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, Span) &&
           Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Rtv->PitchBytes, Rtv->Height, FALSE), Span);
}

static BOOLEAN
Ps4DsvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    ULONGLONG HeightAligned = 0ULL;
    ULONGLONG ZBytes = 0ULL;

    UNREFERENCED_PARAMETER(Field);

    if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;

        if (!Ps4Gfx7DsvMsaaLayout(Cmd, &Layout))
            return FALSE;
        *Span = Layout.AllocationBytes;
        return TRUE;
    }
    if ((Cmd->DrawFlags & PS4_3D_DRAW_HTILE) != 0UL)
    {
        ULONGLONG HtileOffset, HtileBytes;

        /* A depth plane at the start of a page keeps the alignment of the HTILE behind it. */
        if ((AllocationOffset & (PS4_3D_HTILE_ALIGN - 1UL)) != 0UL ||
            !Ps4WddmRecordHtile(Cmd, &HtileOffset, &HtileBytes))
            return FALSE;
        *Span = HtileOffset + HtileBytes;
        return TRUE;
    }
    if (Cmd->DsvHeight != 0UL && !Ps4SafeAlignUpU64((ULONGLONG)Cmd->DsvHeight, 8ULL, &HeightAligned))
        return FALSE;
    if (!Ps4SafeMulU64((ULONGLONG)Cmd->DsvPitchBytes, HeightAligned, &ZBytes))
        return FALSE;

    if (Ps4WddmDsvHasStencil(Cmd->DsvFormat))
    {
        ULONGLONG ZAligned = 0ULL;
        ULONGLONG StencilPitch = ((ULONGLONG)Cmd->DsvPitchBytes + 3ULL) / 4ULL;
        ULONGLONG StencilBytes = 0ULL;

        if (ZBytes != 0ULL && !Ps4SafeAlignUpU64(ZBytes, 256ULL, &ZAligned))
            return FALSE;
        if (ZAligned != 0ULL)
        {
            ZAligned = Ps4WddmDsvStencilStart(ZBytes, Cmd->DsvStencilOffset);
            if (ZAligned == 0ULL)
                return FALSE;
        }
        if (!Ps4SafeMulU64(StencilPitch, HeightAligned, &StencilBytes))
            return FALSE;
        return Ps4SafeAddU64(ZAligned, StencilBytes, Span);
    }

    *Span = ZBytes;
    return Ps4WddmLayeredSpan(Cmd, ZBytes, Span) != 0;
}

/* The bytes from the first row of a linear surface to the end of the copied rectangle or, if
 * that is more, of its Height rows. */
static BOOLEAN
Ps4CopySurfaceSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ LONG X,
    _In_ LONG Y,
    _In_ ULONG PitchBytes,
    _In_ ULONG Height,
    _Out_ PULONGLONG OutSpan)
{
    const ULONG Bpp = (Cmd->CopyBpp != 0UL) ? Cmd->CopyBpp : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);
    ULONGLONG EndRow = 0ULL;
    ULONGLONG Span = 0ULL;

    if (X < 0 || Y < 0)
        return FALSE;
    if (!Ps4SafeAddU64((ULONGLONG)(ULONG)Y, (ULONGLONG)Cmd->CopyHeight, &EndRow))
        return FALSE;
    if ((ULONGLONG)Height > EndRow)
        EndRow = (ULONGLONG)Height;
    if (!Ps4SafeMulU64((ULONGLONG)PitchBytes, EndRow, &Span))
        return FALSE;

    if (Cmd->CopyHeight != 0UL && Cmd->CopyWidth != 0UL && Bpp != 0UL)
    {
        ULONGLONG LastRow = (ULONGLONG)(ULONG)Y + (ULONGLONG)(Cmd->CopyHeight - 1UL);
        ULONGLONG LastRowOff = 0ULL;
        ULONGLONG EndX = 0ULL;
        ULONGLONG RowEndBytes = 0ULL;
        ULONGLONG ActualEnd = 0ULL;

        if (!Ps4SafeMulU64(LastRow, (ULONGLONG)PitchBytes, &LastRowOff) ||
            !Ps4SafeAddU64((ULONGLONG)(ULONG)X, (ULONGLONG)Cmd->CopyWidth, &EndX) ||
            !Ps4SafeMulU64(EndX, (ULONGLONG)Bpp, &RowEndBytes) ||
            !Ps4SafeAddU64(LastRowOff, RowEndBytes, &ActualEnd))
        {
            return FALSE;
        }
        if (ActualEnd > Span)
            Span = ActualEnd;
    }

    *OutSpan = Span;
    return TRUE;
}

static BOOLEAN
Ps4SrcSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    ULONGLONG DstBytes;

    UNREFERENCED_PARAMETER(Field);

    switch (Cmd->Op)
    {
        case PS4_3D_OP_RESOLVE_RGBA8:
        case PS4_3D_OP_COPY_MSAA_RGBA8:
            return Ps4Gfx7MsaaTransferSpans(Cmd, Span, &DstBytes);
        case PS4_3D_OP_REDUCE_OCCLUSION:
            return (AllocationOffset & 7UL) == 0UL &&
                   Ps4WddmOcclusionReduceSpans(Cmd->CopyWidth, Span, &DstBytes) && *Span != 0ULL;
        case PS4_3D_OP_BLT_VOLUME_SLICE:
            return Ps4Gfx3dVolumeBlitSpans(Cmd, Span, &DstBytes);
        case PS4_3D_OP_COPY_LINEAR:
            *Span = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        case PS4_3D_OP_BLT_CONVERT:
            return Ps4SafeMulU64((ULONGLONG)Cmd->SrcPitchBytes,
                                 (ULONGLONG)(Cmd->SrcHeight != 0UL ? Cmd->SrcHeight : Cmd->CopyHeight), Span);
        case PS4_3D_OP_COPY_2D:
            if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) || PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd))
            {
                PS4_3D_COPY_RECT Rect;

                if (!Ps4WddmCopyRectLayout(Cmd, &Rect))
                    return FALSE;
                *Span = Rect.SrcEnd;
                return TRUE;
            }
            break;
        default:
            break;
    }
    return Ps4CopySurfaceSpan(Cmd, Cmd->SrcX, Cmd->SrcY, Cmd->SrcPitchBytes, Cmd->SrcHeight, Span);
}

static BOOLEAN
Ps4DstSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    ULONGLONG SrcBytes;

    UNREFERENCED_PARAMETER(Field);

    switch (Cmd->Op)
    {
        case PS4_3D_OP_RESOLVE_RGBA8:
        case PS4_3D_OP_COPY_MSAA_RGBA8:
            return Ps4Gfx7MsaaTransferSpans(Cmd, &SrcBytes, Span);
        case PS4_3D_OP_REDUCE_OCCLUSION:
            return (AllocationOffset & 3UL) == 0UL &&
                   Ps4WddmOcclusionReduceSpans(Cmd->CopyWidth, &SrcBytes, Span);
        case PS4_3D_OP_TIMESTAMP:
            *Span = PS4_3D_TIMESTAMP_BYTES;
            return (AllocationOffset & 7UL) == 0UL;
        case PS4_3D_OP_BLT_VOLUME_SLICE:
            return Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcBytes, Span);
        case PS4_3D_OP_DRAW:
            if ((Cmd->DrawFlags & (PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_SO_STATS)) != 0UL)
            {
                *Span = (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0UL ? sizeof(PS4_3D_OCCLUSION_RESULT)
                                                                       : sizeof(PS4_3D_SO_STATS_RESULT);
                return (AllocationOffset & 7UL) == 0UL;
            }
            break;
        case PS4_3D_OP_COPY_LINEAR:
            *Span = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        case PS4_3D_OP_BLT_CONVERT:
            return Ps4SafeMulU64((ULONGLONG)Cmd->DstPitchBytes,
                                 (ULONGLONG)(Cmd->DstHeight != 0UL ? Cmd->DstHeight : Cmd->CopyHeight), Span);
        case PS4_3D_OP_COPY_2D:
            if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) || PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd))
            {
                PS4_3D_COPY_RECT Rect;

                if (!Ps4WddmCopyRectLayout(Cmd, &Rect))
                    return FALSE;
                *Span = Rect.DstEnd;
                return TRUE;
            }
            break;
        default:
            break;
    }
    return Ps4CopySurfaceSpan(Cmd, Cmd->DstX, Cmd->DstY, Cmd->DstPitchBytes, Cmd->DstHeight, Span);
}

static BOOLEAN
Ps4IndexBufferSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Field);
    UNREFERENCED_PARAMETER(AllocationOffset);
    *Span = (ULONGLONG)Cmd->IndexBufferByteSize;
    return TRUE;
}

static BOOLEAN
Ps4IndirectBufferSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Field);
    UNREFERENCED_PARAMETER(AllocationOffset);
    *Span = (Cmd->IndirectBufferByteSize != 0UL) ? (ULONGLONG)Cmd->IndirectBufferByteSize : 12ULL;
    return TRUE;
}

static BOOLEAN
Ps4CodeSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Cmd);
    UNREFERENCED_PARAMETER(AllocationOffset);
    *Span = (ULONGLONG)((const PS4_3D_SHADER_BINDING *)Field)->CodeSizeBytes;
    return TRUE;
}

/* The program of a stage that the record cannot be without. */
static BOOLEAN
Ps4StageCodeSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    return Ps4CodeSpan(Cmd, Field, AllocationOffset, Span) && *Span != 0ULL;
}

static BOOLEAN
Ps4GsRingSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    ULONG EsGsBytes, GsVsBytes, TotalBytes;

    UNREFERENCED_PARAMETER(Field);
    UNREFERENCED_PARAMETER(AllocationOffset);

    if (!Ps4WddmGeometryGsRingSizes(Ps4WddmPointGsInputVertices(Cmd), Cmd->PointGs.EsItemDwords,
                                    Cmd->PointGs.GsVertexDwords, Cmd->PointGs.MaxVertices,
                                    &EsGsBytes, &GsVsBytes, &TotalBytes) ||
        TotalBytes != Cmd->PointGs.RingBytes)
        return FALSE;
    *Span = TotalBytes;
    return TRUE;
}

/* A vertex or constant buffer. */
static BOOLEAN
Ps4BufferSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Cmd);
    UNREFERENCED_PARAMETER(AllocationOffset);
    *Span = (ULONGLONG)((const PS4_3D_BUFFER_BINDING *)Field)->ByteSize;
    return TRUE;
}

/* A buffer view or an image of one level with PitchBytes per row. */
static BOOLEAN
Ps4PlainViewSpan(
    _In_ const PS4_3D_SRV_BINDING *View,
    _In_ ULONGLONG PitchBytes,
    _Out_ PULONGLONG Span)
{
    const ULONG Slices = (View->DepthOrArray != 0UL) ? View->DepthOrArray : 1UL;
    ULONG HeightRows = View->Height;
    ULONGLONG SliceBytes = 0ULL;
    ULONGLONG RectSpan = 0ULL;

    if ((View->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
    {
        *Span = (ULONGLONG)View->ByteSize;
        return TRUE;
    }
    if (Ps4Gfx3dFormatIsBlockCompressed(View->Format))
        HeightRows = (HeightRows + 3UL) / 4UL;
    else if ((View->Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
        HeightRows = (HeightRows + 7UL) & ~7UL;
    if (HeightRows == 0UL)
        HeightRows = 1UL;
    if (!Ps4SafeMulU64(PitchBytes, (ULONGLONG)Ps4WddmSliceRows(View, HeightRows), &SliceBytes) ||
        !Ps4SafeMulU64(SliceBytes, (ULONGLONG)Slices, &RectSpan))
        return FALSE;
    *Span = max((ULONGLONG)View->ByteSize, RectSpan);
    return TRUE;
}

static BOOLEAN
Ps4MsaaSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    if (Ps4WddmIsMsaaD32S8Srv(Srv->Format) || Ps4WddmMsaaDepthSrvBpp(Srv->Format))
        return Ps4Gfx7DepthSrvPatchSpan(Cmd, Srv, AllocationOffset, Span);
    return Ps4Gfx7ColorSrvPatchSpan(Cmd, Srv, AllocationOffset, Span);
}

static BOOLEAN
Ps4SrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    const PS4_3D_SRV_BINDING *Srv = (const PS4_3D_SRV_BINDING *)Field;
    ULONG WidthElems;

    if (Ps4WddmIsMsaaSrv(Srv))
        return Ps4MsaaSrvSpan(Cmd, Srv, AllocationOffset, Span);
    if (!Ps4WddmValidResourceMinLod(Srv))
        return FALSE;
    if (Srv->Format == PS4_3D_FMT_S8_UINT_IN_Y)
        return Ps4Gfx3dStencilSrvSpan(Srv, Span);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
        return Ps4Gfx3dNativeMipsSrvSpan(Srv, Span);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
        return Ps4Gfx3dBcTiledSrvSpan(Cmd, Srv, Span);
    if ((Srv->Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL)
        return Ps4Gfx3dNativeMip2dSrvSpan(Srv, Span);
    if (PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) && PS4_3D_SRV_IS_VOLUME(Srv->Flags))
        return Ps4Gfx3dVolumeSrvSpan(Srv, Span);

    /* The image descriptor never uses a pitch below the width. */
    WidthElems = Ps4Gfx3dFormatIsBlockCompressed(Srv->Format) ? (Srv->Width + 3UL) / 4UL : Srv->Width;
    return Ps4PlainViewSpan(Srv, max((ULONGLONG)Srv->PitchBytes,
                                     (ULONGLONG)WidthElems * Ps4Gfx3dFormatBytesPerPixel(Srv->Format)), Span);
}

/* The views of a record with separate VS and PS tables. */
static BOOLEAN
Ps4SeparateSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Cmd);
    UNREFERENCED_PARAMETER(AllocationOffset);
    return Ps4WddmSeparateSrvSpan((const PS4_3D_SRV_BINDING *)Field, Span);
}

static BOOLEAN
Ps4UavSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    const PS4_3D_SRV_BINDING *Uav = (const PS4_3D_SRV_BINDING *)Field;

    UNREFERENCED_PARAMETER(Cmd);
    UNREFERENCED_PARAMETER(AllocationOffset);
    return (Uav->Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) == 0UL &&
           Ps4PlainViewSpan(Uav, (ULONGLONG)Uav->PitchBytes, Span);
}

/* Stream output and the cursor of DrawAuto. */
static BOOLEAN
Ps4SoSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    const ULONG Offset = (ULONG)((const UCHAR *)Field - (const UCHAR *)Cmd);
    const ULONG FirstUav = FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs);

    if (Ps4WddmSoPatchSpan(Cmd, Offset, AllocationOffset, Span))
        return TRUE;

    /* FIXME: An offset that is not aligned should fail here. It passes with the span of the
     * compute binding that the union has in the same place, and only the translation of the
     * patched record refuses it. */
    if (Offset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs))
        return Ps4CodeSpan(Cmd, Field, AllocationOffset, Span);
    if (Offset >= FirstUav && Offset < FirstUav + sizeof(Cmd->CsUavs) &&
        (Offset - FirstUav) % sizeof(Cmd->CsUavs[0]) == 0U)
        return Ps4UavSpan(Cmd, Field, AllocationOffset, Span);
    return FALSE;
}

/* A binding of a 4EXT section. */
static BOOLEAN
Ps4ExtSrvSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    const PS4_3D_SRV_BINDING *Srv = (const PS4_3D_SRV_BINDING *)Field;

    if (Ps4WddmIsMsaaSrv(Srv))
        return Ps4MsaaSrvSpan(Cmd, Srv, AllocationOffset, Span);
    return ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL || (AllocationOffset & 255UL) == 0UL) &&
           Ps4Gfx3dExtSrvSpan(Cmd, Srv, Span);
}

static BOOLEAN
Ps4PsUavSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const VOID *Field,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    UNREFERENCED_PARAMETER(Cmd);
    return Ps4WddmValidPsUav((const PS4_3D_SRV_BINDING *)Field, AllocationOffset, Span);
}

/* The compute bindings share their place with these parts of a draw. */
#define PS4_3D_FACTS_OVER_CS (PS4_3D_FACT_TESS | PS4_3D_FACT_SO | PS4_3D_FACT_POINT_GS | PS4_3D_FACT_MRT | \
                              PS4_3D_FACT_VS_SRVS)

#define PS4_3D_ONE(Field) \
    FIELD_OFFSET(PS4_WDDM_3D_CMD, Field), 0UL, 1UL
#define PS4_3D_EACH(Array, Address) \
    FIELD_OFFSET(PS4_WDDM_3D_CMD, Array[0] Address), sizeof(((PS4_WDDM_3D_CMD *)0)->Array[0]), \
    RTL_NUMBER_OF(((PS4_WDDM_3D_CMD *)0)->Array)
#define PS4_3D_TESS_ONE(Field) \
    FIELD_OFFSET(PS4_3D_TESS_DRAW, Field), 0UL, 1UL
#define PS4_3D_SO_ENABLED(Address) \
    (FIELD_OFFSET(PS4_3D_SO_TARGET, Enabled) - FIELD_OFFSET(PS4_3D_SO_TARGET, Address))

/*
 * Every address of the fixed part of a record. Where the places of two rows overlap, the first
 * one that the record has decides about a patch; every row that it has is cleared.
 */
static const PS4_3D_SLOT_ROW Ps43dSlotRows[] =
{
    /* Offset, stride and count
     *   Need, not, not patched, flags, enabled delta, align mask, bytes, span */
    { PS4_3D_ONE(DrawAuto.CursorAddress),
      PS4_3D_FACT_DRAW_AUTO, 0, 0, 0, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_TESS_ONE(Hs.CodeAddress),
      PS4_3D_FACT_TESS, 0, 0, PS4_3D_SLOT_TESS, 0, 255, 0, Ps4StageCodeSpan },
    { PS4_3D_TESS_ONE(Ds.CodeAddress),
      PS4_3D_FACT_TESS, 0, 0, PS4_3D_SLOT_TESS, 0, 255, 0, Ps4StageCodeSpan },
    { PS4_3D_TESS_ONE(RingAddress),
      PS4_3D_FACT_TESS, 0, 0, PS4_3D_SLOT_TESS | PS4_3D_SLOT_WRITE, 0, 255, PS4_GFX7_TESS_RING_BYTES, NULL },
    { PS4_3D_ONE(So.BufferAddress),
      PS4_3D_FACT_SO_ONE, 0, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_ONE(So.CursorAddress),
      PS4_3D_FACT_SO_ONE, 0, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_EACH(SoSlots, .BufferAddress),
      PS4_3D_FACT_SO_SLOTS, 0, 0, PS4_3D_SLOT_WRITE, PS4_3D_SO_ENABLED(BufferAddress), 0, 0, Ps4SoSpan },
    { PS4_3D_EACH(SoSlots, .CursorAddress),
      PS4_3D_FACT_SO_SLOTS, 0, 0, PS4_3D_SLOT_WRITE, PS4_3D_SO_ENABLED(CursorAddress), 0, 0, Ps4SoSpan },
    { PS4_3D_EACH(GsSo.Targets, .BufferAddress),
      PS4_3D_FACT_SO_STREAMS, 0, 0, PS4_3D_SLOT_WRITE, PS4_3D_SO_ENABLED(BufferAddress), 0, 0, Ps4SoSpan },
    { PS4_3D_EACH(GsSo.Targets, .CursorAddress),
      PS4_3D_FACT_SO_STREAMS, 0, 0, PS4_3D_SLOT_WRITE, PS4_3D_SO_ENABLED(CursorAddress), 0, 0, Ps4SoSpan },
    { PS4_3D_ONE(GsSo.Geometry.Gs.CodeAddress),
      PS4_3D_FACT_SO_GS, 0, 0, 0, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_ONE(GsSo.Geometry.GsCopyVs.CodeAddress),
      PS4_3D_FACT_SO_GS, 0, 0, 0, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_ONE(GsSo.Geometry.RingAddress),
      PS4_3D_FACT_SO_GS, 0, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4SoSpan },
    { PS4_3D_ONE(PointGs.Gs.CodeAddress),
      PS4_3D_FACT_POINT_GS, 0, 0, 0, 0, 255, 0, Ps4StageCodeSpan },
    { PS4_3D_ONE(PointGs.GsCopyVs.CodeAddress),
      PS4_3D_FACT_POINT_GS, 0, 0, 0, 0, 255, 0, Ps4StageCodeSpan },
    { PS4_3D_ONE(PointGs.RingAddress),
      PS4_3D_FACT_POINT_GS, 0, 0, PS4_3D_SLOT_WRITE, 0, 511, 0, Ps4GsRingSpan },
    { PS4_3D_EACH(GsMrt.Mrt.Rtvs, .Address),
      PS4_3D_FACT_MRT | PS4_3D_FACT_POINT_GS, 0, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4MrtSpan },
    { PS4_3D_EACH(Mrt.Rtvs, .Address),
      PS4_3D_FACT_MRT, PS4_3D_FACT_POINT_GS, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4MrtSpan },
    { PS4_3D_EACH(VsSrvs, .Address),
      PS4_3D_FACT_VS_SRVS, 0, 0, 0, 0, 255, 0, Ps4SeparateSrvSpan },
    { PS4_3D_ONE(Cs.CodeAddress),
      0, PS4_3D_FACTS_OVER_CS | PS4_3D_FACT_DRAW_AUTO, 0, 0, 0, 0, 0, Ps4CodeSpan },
    { PS4_3D_EACH(CsUavs, .Address),
      0, PS4_3D_FACTS_OVER_CS | PS4_3D_FACT_DRAW_AUTO, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4UavSpan },
    /* FIXME: No DrawAuto uses them, so they should be no slots. */
    { PS4_3D_EACH(CsUavs, .Address),
      PS4_3D_FACT_DRAW_AUTO, PS4_3D_FACTS_OVER_CS, 0, PS4_3D_SLOT_WRITE | PS4_3D_SLOT_UNCLEARED, 0, 0, 0, Ps4UavSpan },

    { PS4_3D_ONE(PredicateAddress),
      PS4_3D_FACT_PREDICATE, 0, 0, 0, 0, 3, sizeof(ULONG), NULL },
    { PS4_3D_ONE(ResourcePredicateAddress),
      PS4_3D_FACT_RESOURCE_PREDICATE, 0, 0, PS4_3D_SLOT_FIXED, 0, 3, sizeof(ULONG), NULL },
    { PS4_3D_ONE(RtvAddress),
      0, 0, PS4_3D_FACT_NO_RTV, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4RtvSpan },
    { PS4_3D_ONE(DsvAddress),
      0, 0, PS4_3D_FACT_NO_DSV, PS4_3D_SLOT_WRITE | PS4_3D_SLOT_DSV, 0, 0, 0, Ps4DsvSpan },
    { PS4_3D_ONE(PipelineStatsAddress),
      PS4_3D_FACT_PIPELINE_STATS, 0, 0, PS4_3D_SLOT_WRITE, 0, 7, sizeof(PS4_3D_PIPELINE_RESULT), NULL },
    { PS4_3D_ONE(SrcAddress),
      0, 0, PS4_3D_FACT_NO_SRC, PS4_3D_SLOT_FIXED, 0, 0, 0, Ps4SrcSpan },
    { PS4_3D_ONE(DstAddress),
      0, 0, 0, PS4_3D_SLOT_WRITE | PS4_3D_SLOT_FIXED, 0, 0, 0, Ps4DstSpan },
    { PS4_3D_ONE(IndexBufferAddress),
      0, 0, PS4_3D_FACT_NO_INDEX, 0, 0, 0, 0, Ps4IndexBufferSpan },
    { PS4_3D_ONE(IndirectBufferAddress),
      0, 0, PS4_3D_FACT_NO_INDIRECT, 0, 0, 0, 0, Ps4IndirectBufferSpan },
    { PS4_3D_EACH(CsCounters.Addresses, ),
      PS4_3D_FACT_CS_COUNTERS, 0, 0, PS4_3D_SLOT_WRITE | PS4_3D_SLOT_MASKED, 0, 3, PS4_3D_CS_COUNTER_BYTES, NULL },
    { PS4_3D_ONE(Vs.CodeAddress),
      0, PS4_3D_FACT_CS_COUNTERS, 0, 0, 0, 0, 0, Ps4CodeSpan },
    { PS4_3D_ONE(Ps.CodeAddress),
      0, 0, PS4_3D_FACT_NO_PS, 0, 0, 0, 0, Ps4CodeSpan },
    { PS4_3D_EACH(Vbs, .Address),
      0, 0, 0, 0, 0, 0, 0, Ps4BufferSpan },
    { PS4_3D_EACH(ExtendedVbs, .Address),
      PS4_3D_FACT_EXTENDED_VBS, 0, 0, 0, 0, 0, 0, Ps4BufferSpan },
    { PS4_3D_EACH(VsCbs, .Address),
      0, 0, 0, 0, 0, 0, 0, Ps4BufferSpan },
    { PS4_3D_EACH(PsCbs, .Address),
      0, 0, 0, 0, 0, 0, 0, Ps4BufferSpan },
    { PS4_3D_EACH(PsSrvs, .Address),
      0, PS4_3D_FACT_VS_SRVS, 0, 0, 0, 0, 0, Ps4SrvSpan },
    { PS4_3D_EACH(PsSrvs, .Address),
      PS4_3D_FACT_VS_SRVS, 0, 0, 0, 0, 255, 0, Ps4SeparateSrvSpan },
};

/* The slots of the 4EXT sections, which Ps4WddmExtSrvPatchTarget finds. */
static const PS4_3D_SLOT_ROW Ps43dExtSrvRow =
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, Ps4ExtSrvSpan };
static const PS4_3D_SLOT_ROW Ps43dExtScratchRow =
    { 0, 0, 0, 0, 0, 0, PS4_3D_SLOT_WRITE, 0, 255, 0, Ps4ExtSrvSpan };
static const PS4_3D_SLOT_ROW Ps43dExtPsUavRow =
    { 0, 0, 0, 0, 0, 0, PS4_3D_SLOT_WRITE, 0, 0, 0, Ps4PsUavSpan };

#undef PS4_3D_ONE
#undef PS4_3D_EACH
#undef PS4_3D_TESS_ONE
#undef PS4_3D_SO_ENABLED

/* PS4_3D_FACT_* of the record. Patching its addresses does not change them. */
static ULONG
Ps4Get3dRecordFacts(
    _In_ const PS4_WDDM_3D_CMD *Cmd)
{
    ULONG Facts = 0UL;

    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
        Facts |= PS4_3D_FACT_DRAW_AUTO;
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        Facts |= PS4_3D_FACT_TESS;
        if ((Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) == 0UL)
            Facts |= PS4_3D_FACT_NO_INDEX;
        if ((Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) == 0UL)
            Facts |= PS4_3D_FACT_NO_INDIRECT;
    }
    if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
    {
        Facts |= PS4_3D_FACT_SO;
        if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
            Facts |= PS4_3D_FACT_SO_ONE;
        else if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
            Facts |= PS4_3D_FACT_SO_SLOTS;
        else
            Facts |= PS4_3D_FACT_SO_STREAMS | (Cmd->GsSo.GeometryPresent ? PS4_3D_FACT_SO_GS : 0UL);
        /* Without rasterization. The one-slot and four-slot layouts have no such field, but the
         * same place decides there, too. */
        if (Cmd->GsSo.RasterizedStream == 0xFFFFFFFFUL)
            Facts |= PS4_3D_FACT_NO_RTV | PS4_3D_FACT_NO_DSV | PS4_3D_FACT_NO_PS;
    }
    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
        Facts |= PS4_3D_FACT_POINT_GS;
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
        Facts |= PS4_3D_FACT_MRT;
    if (PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd))
        Facts |= PS4_3D_FACT_CS_COUNTERS;
    if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        Facts |= PS4_3D_FACT_VS_SRVS;
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd))
        Facts |= PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd) ? PS4_3D_FACT_RESOURCE_PREDICATE :
                                                              PS4_3D_FACT_PREDICATE;
    if (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd))
        Facts |= PS4_3D_FACT_PIPELINE_STATS;
    if (Ps4WddmVbCount(Cmd) > PS4_3D_MAX_VBS)
        Facts |= PS4_3D_FACT_EXTENDED_VBS;

    if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
        Facts |= PS4_3D_FACT_NO_DSV;
    if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        Facts |= PS4_3D_FACT_NO_RTV;

    if (Cmd->Op == PS4_3D_OP_TIMESTAMP || Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION ||
        Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
        Facts |= PS4_3D_FACT_FIXED;
    if (Cmd->Op == PS4_3D_OP_TIMESTAMP ||
        (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION && Cmd->CopyWidth == 0UL))
        Facts |= PS4_3D_FACT_NO_SRC;
    return Facts;
}

static BOOLEAN
Ps43dRecordHasRow(
    _In_ const PS4_3D_SLOT_ROW *Row,
    _In_ ULONG Facts)
{
    return (Facts & Row->Need) == Row->Need && (Facts & Row->Not) == 0UL;
}

/* Clears every address, so that only validated patches can put one into the record. */
static VOID
Ps4Zero3dCmdAddresses(
    _Inout_ PPS4_WDDM_3D_CMD Cmd)
{
    const ULONG Facts = Ps4Get3dRecordFacts(Cmd);
    const PS4_3D_EXT_SECTION *Section;
    ULONG r, i;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL;
         Section = Ps4WddmNextExtSection(Cmd, Section))
    {
        PS4_3D_SRV_BINDING *Srvs = (PS4_3D_SRV_BINDING *)Ps4WddmExtSrvs(Section);

        for (i = 0; i < Section->Count; ++i)
            Srvs[i].Address = 0ULL;
    }

    for (r = 0; r < RTL_NUMBER_OF(Ps43dSlotRows); ++r)
    {
        const PS4_3D_SLOT_ROW *Row = &Ps43dSlotRows[r];
        PUCHAR First = (PUCHAR)Cmd + Row->Offset;

        if (!Ps43dRecordHasRow(Row, Facts) || (Row->Flags & PS4_3D_SLOT_UNCLEARED) != 0UL)
            continue;
        if ((Row->Flags & PS4_3D_SLOT_TESS) != 0UL)
            First += Ps4WddmTessOffset(Cmd);
        for (i = 0; i < Row->Count; ++i)
            *(PULONGLONG)(First + i * Row->Stride) = 0ULL;
    }
}

/* Finds the address at RecordOffset. FALSE if the record takes no patch there. */
static BOOLEAN
Ps4Find3dPatchSlot(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ ULONG Facts,
    _In_ ULONG RecordOffset,
    _Out_ PS4_3D_PATCH_SLOT *Slot)
{
    ULONG r;

    Slot->Row = NULL;
    Slot->Field = (const UCHAR *)Cmd + RecordOffset;
    if (RecordOffset >= sizeof(*Cmd))
    {
        const PS4_3D_SRV_BINDING *Srv = Ps4WddmExtSrvPatchTarget(Cmd, RecordOffset);

        if (Srv != NULL)
            Slot->Row = Ps4WddmIsExtPsUav(Cmd, Srv) ? &Ps43dExtPsUavRow :
                        Srv == Ps4WddmScratchRing(Cmd) ? &Ps43dExtScratchRow : &Ps43dExtSrvRow;
        return Srv != NULL;
    }

    for (r = 0; r < RTL_NUMBER_OF(Ps43dSlotRows); ++r)
    {
        const PS4_3D_SLOT_ROW *Row = &Ps43dSlotRows[r];
        ULONG First = Row->Offset;
        ULONG Index = 0UL;

        if (!Ps43dRecordHasRow(Row, Facts) || (Facts & Row->NotPatched) != 0UL ||
            ((Facts & PS4_3D_FACT_FIXED) != 0UL && (Row->Flags & PS4_3D_SLOT_FIXED) == 0UL))
            continue;
        if ((Row->Flags & PS4_3D_SLOT_TESS) != 0UL)
            First += Ps4WddmTessOffset(Cmd);
        if (RecordOffset != First)
        {
            if (RecordOffset < First || Row->Stride == 0UL || (RecordOffset - First) % Row->Stride != 0UL)
                continue;
            Index = (RecordOffset - First) / Row->Stride;
            if (Index >= Row->Count)
                continue;
        }
        if ((Row->Flags & PS4_3D_SLOT_MASKED) != 0UL && (Cmd->CsCounters.Mask & (1UL << Index)) == 0UL)
            return FALSE;
        if (Row->EnabledDelta != 0UL &&
            *(const ULONG *)((const UCHAR *)Slot->Field + Row->EnabledDelta) == 0UL)
            return FALSE;
        Slot->Row = Row;
        return TRUE;
    }
    return FALSE;
}

/* The bytes that the GPU may access behind a slot of Ps4Find3dPatchSlot. FALSE if the binding
 * is not valid or AllocationOffset is not aligned as it needs. */
static BOOLEAN
Ps4Compute3dPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_PATCH_SLOT *Slot,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG Span)
{
    *Span = Slot->Row->Bytes;
    return (AllocationOffset & Slot->Row->AlignMask) == 0UL &&
           (Slot->Row->Span == NULL || Slot->Row->Span(Cmd, Slot->Field, AllocationOffset, Span));
}
