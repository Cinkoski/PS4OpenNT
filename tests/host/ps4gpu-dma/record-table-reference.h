/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Address clearing and patch checks of P43D records before ps4_wddm_3d_slots.h,
 *              kept as the reference that the table must match
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 *
 * Do not extend it. A deliberate change of the rules belongs to the exceptions of
 * record-table-test.c, or retires this reference.
 */

/* Whether RecordOffset is that of an address in an array of bindings, and of which one. */
static __inline BOOLEAN
OldBindingPatchIndex(
    _In_ UINT RecordOffset,
    _In_ UINT FirstAddress,
    _In_ UINT Stride,
    _In_ UINT Count,
    _Out_ UINT *Index)
{
    const UINT Delta = RecordOffset - FirstAddress;

    *Index = Delta / Stride;
    return RecordOffset >= FirstAddress && *Index < Count && Delta % Stride == 0U;
}

static __inline BOOLEAN
OldVbPatchIndex(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ UINT *Index)
{
    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VBS, Index))
        return TRUE;
    if (!OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs[0].Address),
                              sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_EXTENDED_VBS, Index))
        return FALSE;
    *Index += PS4_3D_MAX_VBS;
    return *Index < Ps4WddmVbCount(Cmd);
}

static const PS4_3D_RTV_BINDING *
OldMrtPatchTarget(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        for (UINT i = 0; i < RTL_NUMBER_OF(Cmd->Mrt.Rtvs); ++i)
            if (RecordOffset == Ps4WddmMrtPatchOffset(Cmd, i))
                return &Ps4WddmMrt(Cmd)->Rtvs[i];
    }
    return NULL;
}

static BOOLEAN
OldIsCsCounterPatchSlot(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    if (!PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd))
        return FALSE;

    for (UINT i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
        if (RecordOffset == PS4_3D_CS_COUNTER_PATCH_OFFSET(i))
            return (Cmd->CsCounters.Mask & (1UL << i)) != 0;
    return FALSE;
}

static const PS4_3D_SRV_BINDING *
OldSeparateSrvPatchTarget(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset)
{
    UINT i;

    if (!PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        return NULL;
    for (i = 0; i < PS4_3D_MAX_VS_SRVS; ++i)
        if (RecordOffset == PS4_3D_VS_SRV_PATCH_OFFSET(i))
            return &Cmd->VsSrvs[i];
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs) + i * sizeof(PS4_3D_SRV_BINDING) +
                            FIELD_OFFSET(PS4_3D_SRV_BINDING, Address))
            return &Cmd->PsSrvs[i];
    return NULL;
}

static BOOLEAN
OldIsValid3dPatchSlot(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ PBOOLEAN IsWriteTarget,
    _Out_ PBOOLEAN IsDsvSlot)
{
    UINT i;

    *IsWriteTarget = FALSE;
    *IsDsvSlot = FALSE;

    if (RecordOffset >= sizeof(*Cmd))
    {
        const PS4_3D_SRV_BINDING *Srv = Ps4WddmExtSrvPatchTarget(Cmd, RecordOffset);

        *IsWriteTarget = Srv != NULL && (Srv == Ps4WddmScratchRing(Cmd) || Ps4WddmIsExtPsUav(Cmd, Srv));
        return Srv != NULL;
    }

    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd) &&
        RecordOffset == PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET)
        return TRUE;

    /* Before the other parts of the record, which reject the rest of the union. */
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        if (RecordOffset == PS4_3D_TESS_HS_PATCH_OFFSET(Cmd) || RecordOffset == PS4_3D_TESS_DS_PATCH_OFFSET(Cmd))
            return TRUE;
        if (RecordOffset == PS4_3D_TESS_RING_PATCH_OFFSET(Cmd))
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
    }

    if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
    {
        if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO &&
            (RecordOffset == PS4_3D_SO_BUFFER_PATCH_OFFSET ||
             RecordOffset == PS4_3D_SO_CURSOR_PATCH_OFFSET))
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
        for (i = 0; i < 4UL; ++i)
        {
            BOOLEAN Slots = PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) ==
                            PS4_WDDM_3D_CMD_VERSION_SO_SLOTS;
            BOOLEAN GsSo = PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd);
            UINT BufferOffset = Slots ? PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i) :
                                PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i);
            UINT CursorOffset = Slots ? PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i) :
                                PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i);
            if ((Slots || GsSo) &&
                (RecordOffset == BufferOffset || RecordOffset == CursorOffset))
            {
                *IsWriteTarget = TRUE;
                return Slots ? Cmd->SoSlots[i].Enabled :
                               Cmd->GsSo.Targets[i].Enabled;
            }
        }
        if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent)
        {
            if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress) ||
                RecordOffset ==
                    FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.GsCopyVs.CodeAddress))
                return TRUE;
            if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress))
            {
                *IsWriteTarget = TRUE;
                return TRUE;
            }
        }
        if ((RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, So) &&
             RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs)) ||
            (Cmd->GsSo.RasterizedStream == 0xFFFFFFFFUL &&
             (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress) ||
              RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress) ||
              RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))))
            return FALSE;
    }

    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        if (RecordOffset == PS4_3D_POINT_GS_CODE_PATCH_OFFSET ||
            RecordOffset == PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET)
            return TRUE;
        if (RecordOffset == PS4_3D_POINT_GS_RING_PATCH_OFFSET)
        {
            *IsWriteTarget = TRUE;
            return TRUE;
        }
        if (RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, PointGs) &&
            RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs) &&
            OldMrtPatchTarget(Cmd, RecordOffset) == NULL)
            return FALSE;
    }

    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        if ((RecordOffset >= FIELD_OFFSET(PS4_WDDM_3D_CMD, Tess) &&
             RecordOffset < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs) &&
             OldMrtPatchTarget(Cmd, RecordOffset) == NULL) ||
            (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress) &&
             (Cmd->DrawFlags & PS4_3D_DRAW_INDEXED) == 0UL) ||
            (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress) &&
             (Cmd->DrawFlags & PS4_3D_DRAW_INDIRECT) == 0UL))
            return FALSE;
    }

    if ((PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress)) ||
        (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd) && !PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress)))
        return FALSE;

    if (Cmd->Op == PS4_3D_OP_TIMESTAMP)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget;
    }
    if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget || RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
               (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd));
    }
    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
    {
        *IsWriteTarget = RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
        return *IsWriteTarget || (Cmd->CopyWidth != 0UL &&
            RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress));
    }
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
        RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
        return TRUE;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress) ||
        (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress)) ||
        OldMrtPatchTarget(Cmd, RecordOffset) != NULL ||
        OldIsCsCounterPatchSlot(Cmd, RecordOffset))
    {
        *IsWriteTarget = TRUE;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress))
    {
        *IsWriteTarget = TRUE;
        *IsDsvSlot = TRUE;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress) ||
        (!PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) &&
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress)) ||
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))
    {
        return TRUE;
    }

    if (OldVbPatchIndex(Cmd, RecordOffset, &i))
    {
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VS_CBS, &i))
    {
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_PS_CBS, &i))
    {
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_PS_SRVS, &i))
    {
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
        return FALSE;

    if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
        return OldSeparateSrvPatchTarget(Cmd, RecordOffset) != NULL;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress))
        return TRUE;

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_CS_UAVS, &i))
    {
        *IsWriteTarget = TRUE;
        return TRUE;
    }

    return FALSE;
}

static BOOLEAN
OldSafeMulU64(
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
OldSafeAddU64(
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
OldSafeAlignUpU64(
    _In_ ULONGLONG Value,
    _In_ ULONGLONG Align,
    _Out_ PULONGLONG Out)
{
    ULONGLONG Sum;

    if (!OldSafeAddU64(Value, Align - 1ULL, &Sum))
        return FALSE;
    *Out = Sum & ~(Align - 1ULL);
    return TRUE;
}

static VOID
OldZero3dCmdAddresses(
    _Inout_ PPS4_WDDM_3D_CMD Cmd)
{
    const PS4_3D_EXT_SECTION *Section;
    UINT i;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section != NULL;
         Section = Ps4WddmNextExtSection(Cmd, Section))
    {
        PS4_3D_SRV_BINDING *Srvs = (PS4_3D_SRV_BINDING *)Ps4WddmExtSrvs(Section);

        for (i = 0; i < Section->Count; ++i)
            Srvs[i].Address = 0ULL;
    }

    Cmd->RtvAddress = 0ULL;
    Cmd->DsvAddress = 0ULL;
    Cmd->SrcAddress = 0ULL;
    Cmd->DstAddress = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && !PS4_WDDM_3D_CMD_IS_PREDICABLE_RESOURCE(Cmd))
        Cmd->PredicateAddress = 0ULL;
    Cmd->IndexBufferAddress = 0ULL;
    Cmd->IndirectBufferAddress = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd))
        RtlZeroMemory(Cmd->CsCounters.Addresses, sizeof(Cmd->CsCounters.Addresses));
    else
        Cmd->Vs.CodeAddress = 0ULL;
    Cmd->Ps.CodeAddress = 0ULL;

    for (i = 0; i < Ps4WddmVbCount(Cmd); ++i)
        Ps4WddmVbMutable(Cmd, i)->Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_VS_CBS; ++i)
        Cmd->VsCbs[i].Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_PS_CBS; ++i)
        Cmd->PsCbs[i].Address = 0ULL;
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        Cmd->PsSrvs[i].Address = 0ULL;
    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        for (i = 0; i < RTL_NUMBER_OF(Cmd->Mrt.Rtvs); ++i)
            Ps4WddmMrtMutable(Cmd)->Rtvs[i].Address = 0ULL;
    }
    if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        PS4_3D_TESS_DRAW *Tess = Ps4WddmTessMutable(Cmd);

        Tess->Hs.CodeAddress = 0ULL;
        Tess->Ds.CodeAddress = 0ULL;
        Tess->RingAddress = 0ULL;
    }
    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        Cmd->PointGs.Gs.CodeAddress = 0ULL;
        Cmd->PointGs.GsCopyVs.CodeAddress = 0ULL;
        Cmd->PointGs.RingAddress = 0ULL;
    }
    else if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        /* Cleared above. */
    }
    else if (PS4_WDDM_3D_CMD_HAS_VS_SRVS(Cmd))
    {
        for (i = 0; i < PS4_3D_MAX_VS_SRVS; ++i)
            Cmd->VsSrvs[i].Address = 0ULL;
    }
    else if (PS4_WDDM_3D_CMD_HAS_SO(Cmd))
    {
        if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
        {
            Cmd->So.BufferAddress = 0ULL;
            Cmd->So.CursorAddress = 0ULL;
        }
        else if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
            for (i = 0; i < 4UL; ++i)
            {
                Cmd->SoSlots[i].BufferAddress = 0ULL;
                Cmd->SoSlots[i].CursorAddress = 0ULL;
            }
        else
            for (i = 0; i < 4UL; ++i)
            {
                Cmd->GsSo.Targets[i].BufferAddress = 0ULL;
                Cmd->GsSo.Targets[i].CursorAddress = 0ULL;
                if (Cmd->GsSo.GeometryPresent)
                {
                    Cmd->GsSo.Geometry.Gs.CodeAddress = 0ULL;
                    Cmd->GsSo.Geometry.GsCopyVs.CodeAddress = 0ULL;
                    Cmd->GsSo.Geometry.RingAddress = 0ULL;
                }
            }
    }
    else if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
    {
        Cmd->DrawAuto.CursorAddress = 0ULL;
    }
    else if (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
    {
        Cmd->Cs.CodeAddress = 0ULL;
        for (i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
            Cmd->CsUavs[i].Address = 0ULL;
    }
}

static BOOLEAN
OldMsaaSrvPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ const PS4_3D_SRV_BINDING *Srv,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG OutSpan)
{
    if (Ps4WddmIsMsaaD32S8Srv(Srv->Format) || Ps4WddmMsaaDepthSrvBpp(Srv->Format))
        return Ps4Gfx7DepthSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
    return Ps4Gfx7ColorSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
}

/* The bytes behind the HS, DS and ring address of a tessellation draw. */
static BOOLEAN
OldTessPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _Out_ PULONGLONG Span)
{
    *Span = 0ULL;
    if (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        return FALSE;
    if (RecordOffset == PS4_3D_TESS_HS_PATCH_OFFSET(Cmd))
        *Span = Ps4WddmTess(Cmd)->Hs.CodeSizeBytes;
    else if (RecordOffset == PS4_3D_TESS_DS_PATCH_OFFSET(Cmd))
        *Span = Ps4WddmTess(Cmd)->Ds.CodeSizeBytes;
    else if (RecordOffset == PS4_3D_TESS_RING_PATCH_OFFSET(Cmd))
        *Span = PS4_GFX7_TESS_RING_BYTES;
    else
        return FALSE;
    return TRUE;
}

static BOOLEAN
OldCompute3dPatchSpan(
    _In_ const PS4_WDDM_3D_CMD *Cmd,
    _In_ UINT RecordOffset,
    _In_ ULONG AllocationOffset,
    _Out_ PULONGLONG OutSpan)
{
    const PS4_3D_SRV_BINDING *SeparateSrv = OldSeparateSrvPatchTarget(Cmd, RecordOffset);
    ULONGLONG SoSpan;
    UINT i;

    *OutSpan = 0ULL;
    if (RecordOffset >= sizeof(*Cmd))
    {
        const PS4_3D_SRV_BINDING *Srv = Ps4WddmExtSrvPatchTarget(Cmd, RecordOffset);

        if (Srv == NULL)
            return FALSE;
        if (Ps4WddmIsExtPsUav(Cmd, Srv))
            return Ps4WddmValidPsUav(Srv, AllocationOffset, OutSpan);
        if (Srv == Ps4WddmScratchRing(Cmd) && (AllocationOffset & 255UL) != 0UL)
            return FALSE;
        if (Ps4WddmIsMsaaSrv(Srv))
            return OldMsaaSrvPatchSpan(Cmd, Srv, AllocationOffset, OutSpan);
        return ((Srv->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL || (AllocationOffset & 255UL) == 0UL) &&
               Ps4Gfx3dExtSrvSpan(Cmd, Srv, OutSpan);
    }
    if (SeparateSrv != NULL)
        return (AllocationOffset & 255U) == 0 && Ps4WddmSeparateSrvSpan(SeparateSrv, OutSpan);
    if (Ps4WddmSoPatchSpan(Cmd, RecordOffset, AllocationOffset, &SoSpan))
    {
        *OutSpan = SoSpan;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || Cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8)
    {
        ULONGLONG Src, Dst;
        if (!Ps4Gfx7MsaaTransferSpans(Cmd, &Src, &Dst))
            return FALSE;
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress))
            *OutSpan = Src;
        else if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
            *OutSpan = Dst;
        else if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) && RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
            *OutSpan = sizeof(ULONG);
        else
            return FALSE;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_COPY_2D &&
        (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) ||
         PS4_WDDM_3D_CMD_COPY_2D_RAW(Cmd)) &&
        (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) ||
         RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress)))
    {
        PS4_3D_COPY_RECT Rect;
        if (!Ps4WddmCopyRectLayout(Cmd, &Rect))
            return FALSE;
        *OutSpan = (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress)) ? Rect.SrcEnd : Rect.DstEnd;
        return TRUE;
    }

    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION)
    {
        ULONGLONG Src, Dst;
        if (!Ps4WddmOcclusionReduceSpans(Cmd->CopyWidth, &Src, &Dst))
            return FALSE;
        if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
            *OutSpan = Dst;
        else if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress) && Src)
            *OutSpan = Src;
        else
            return FALSE;
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
        RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd))
    {
        *OutSpan = sizeof(ULONG);
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
            if (!Ps4Gfx7Rgba8TargetLayout(Cmd, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
        {
            if (!Ps4Gfx3dMrtColorSpan(Cmd->RtvFormat, Cmd->RtvWidth, Cmd->RtvHeight,
                                      Cmd->RtvPitchBytes, OutSpan))
                return FALSE;
        }
        else if (!OldSafeMulU64((ULONGLONG)Cmd->RtvPitchBytes,
                                (ULONGLONG)Cmd->RtvHeight,
                                OutSpan))
            return FALSE;
        return Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Cmd->RtvPitchBytes, Cmd->RtvHeight, FALSE),
                                  OutSpan) != 0;
    }

    if (PS4_WDDM_3D_CMD_HAS_MRT(Cmd))
    {
        const PS4_3D_RTV_BINDING *Rtv = OldMrtPatchTarget(Cmd, RecordOffset);
        if (Rtv != NULL && PS4_WDDM_3D_CMD_HAS_MSAA_COLOR(Cmd))
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT Layout;
            if (!Ps4Gfx7MsaaTargetLayout(Cmd, Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        if (Rtv != NULL)
            return Ps4Gfx3dMrtColorSpan(Rtv->Format, Rtv->Width, Rtv->Height, Rtv->PitchBytes, OutSpan) &&
                   Ps4WddmLayeredSpan(Cmd, Ps4WddmLayerBytes(Rtv->PitchBytes, Rtv->Height, FALSE), OutSpan);
    }

    if (OldIsCsCounterPatchSlot(Cmd, RecordOffset))
    {
        *OutSpan = PS4_3D_CS_COUNTER_BYTES;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_MSAA_DEPTH(Cmd))
        {
            PS4_GFX7_MSAA_DEPTH_LAYOUT Layout;
            if (!Ps4Gfx7DsvMsaaLayout(Cmd, &Layout))
                return FALSE;
            *OutSpan = Layout.AllocationBytes;
            return TRUE;
        }
        ULONGLONG HeightAligned = 0ULL;
        ULONGLONG ZBytes = 0ULL;

        if ((Cmd->DrawFlags & PS4_3D_DRAW_HTILE) != 0UL)
        {
            ULONGLONG HtileOffset, HtileBytes;

            /* A depth plane at the start of a page keeps the alignment of the HTILE behind it. */
            if ((AllocationOffset & (PS4_3D_HTILE_ALIGN - 1UL)) != 0UL ||
                !Ps4WddmRecordHtile(Cmd, &HtileOffset, &HtileBytes))
                return FALSE;
            *OutSpan = HtileOffset + HtileBytes;
            return TRUE;
        }
        if (Cmd->DsvHeight != 0UL &&
            !OldSafeAlignUpU64((ULONGLONG)Cmd->DsvHeight, 8ULL, &HeightAligned))
        {
            return FALSE;
        }
        if (!OldSafeMulU64((ULONGLONG)Cmd->DsvPitchBytes, HeightAligned, &ZBytes))
            return FALSE;

        if (Ps4WddmDsvHasStencil(Cmd->DsvFormat))
        {
            ULONGLONG ZAligned = 0ULL;
            ULONGLONG StencilPitch = ((ULONGLONG)Cmd->DsvPitchBytes + 3ULL) / 4ULL;
            ULONGLONG StencilBytes = 0ULL;

            if (ZBytes != 0ULL && !OldSafeAlignUpU64(ZBytes, 256ULL, &ZAligned))
                return FALSE;
            if (ZAligned != 0ULL)
            {
                ZAligned = Ps4WddmDsvStencilStart(ZBytes, Cmd->DsvStencilOffset);
                if (ZAligned == 0ULL)
                    return FALSE;
            }
            if (!OldSafeMulU64(StencilPitch, HeightAligned, &StencilBytes))
                return FALSE;
            return OldSafeAddU64(ZAligned, StencilBytes, OutSpan);
        }

        *OutSpan = ZBytes;
        return Ps4WddmLayeredSpan(Cmd, ZBytes, OutSpan) != 0;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress))
    {
        if (PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd))
        {
            *OutSpan = sizeof(PS4_3D_PIPELINE_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        {
            ULONGLONG DstBytes;
            return Ps4Gfx3dVolumeBlitSpans(Cmd, OutSpan, &DstBytes);
        }
        if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
        {
            *OutSpan = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_CONVERT)
        {
            ULONGLONG Rows = (Cmd->SrcHeight != 0UL)
                ? (ULONGLONG)Cmd->SrcHeight
                : (ULONGLONG)Cmd->CopyHeight;
            return OldSafeMulU64((ULONGLONG)Cmd->SrcPitchBytes, Rows, OutSpan);
        }
        {
            ULONGLONG EndRow = 0ULL;
            ULONGLONG Span = 0ULL;
            ULONG EffBpp = (Cmd->CopyBpp != 0UL)
                ? Cmd->CopyBpp
                : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);

            if (Cmd->SrcX < 0 || Cmd->SrcY < 0)
                return FALSE;
            if (!OldSafeAddU64((ULONGLONG)(ULONG)Cmd->SrcY, (ULONGLONG)Cmd->CopyHeight, &EndRow))
                return FALSE;
            if ((ULONGLONG)Cmd->SrcHeight > EndRow)
                EndRow = (ULONGLONG)Cmd->SrcHeight;
            if (!OldSafeMulU64((ULONGLONG)Cmd->SrcPitchBytes, EndRow, &Span))
                return FALSE;

            if (Cmd->CopyHeight != 0UL && Cmd->CopyWidth != 0UL && EffBpp != 0UL)
            {
                ULONGLONG LastRow = (ULONGLONG)(ULONG)Cmd->SrcY + (ULONGLONG)(Cmd->CopyHeight - 1UL);
                ULONGLONG LastRowOff = 0ULL;
                ULONGLONG EndX = 0ULL;
                ULONGLONG RowEndBytes = 0ULL;
                ULONGLONG ActualEnd = 0ULL;

                if (!OldSafeMulU64(LastRow, (ULONGLONG)Cmd->SrcPitchBytes, &LastRowOff) ||
                    !OldSafeAddU64((ULONGLONG)(ULONG)Cmd->SrcX, (ULONGLONG)Cmd->CopyWidth, &EndX) ||
                    !OldSafeMulU64(EndX, (ULONGLONG)EffBpp, &RowEndBytes) ||
                    !OldSafeAddU64(LastRowOff, RowEndBytes, &ActualEnd))
                {
                    return FALSE;
                }
                if (ActualEnd > Span)
                    Span = ActualEnd;
            }

            *OutSpan = Span;
            return TRUE;
        }
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress))
    {
        if (Cmd->Op == PS4_3D_OP_TIMESTAMP)
        {
            *OutSpan = PS4_3D_TIMESTAMP_BYTES;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_VOLUME_SLICE)
        {
            ULONGLONG SrcBytes;
            return Ps4Gfx3dVolumeBlitSpans(Cmd, &SrcBytes, OutSpan);
        }
        if (Cmd->Op == PS4_3D_OP_DRAW &&
            (Cmd->DrawFlags & PS4_3D_DRAW_OCCLUSION) != 0)
        {
            *OutSpan = sizeof(PS4_3D_OCCLUSION_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_DRAW &&
            (Cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) != 0)
        {
            *OutSpan = sizeof(PS4_3D_SO_STATS_RESULT);
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_COPY_LINEAR)
        {
            *OutSpan = (ULONGLONG)Cmd->CopyWidth;
            return TRUE;
        }
        if (Cmd->Op == PS4_3D_OP_BLT_CONVERT)
        {
            ULONGLONG Rows = (Cmd->DstHeight != 0UL)
                ? (ULONGLONG)Cmd->DstHeight
                : (ULONGLONG)Cmd->CopyHeight;
            return OldSafeMulU64((ULONGLONG)Cmd->DstPitchBytes, Rows, OutSpan);
        }
        {
            ULONGLONG EndRow = 0ULL;
            ULONGLONG Span = 0ULL;
            ULONG EffBpp = (Cmd->CopyBpp != 0UL)
                ? Cmd->CopyBpp
                : Ps4Gfx3dFormatBytesPerPixel(Cmd->CopyFormat);

            if (Cmd->DstX < 0 || Cmd->DstY < 0)
                return FALSE;
            if (!OldSafeAddU64((ULONGLONG)(ULONG)Cmd->DstY, (ULONGLONG)Cmd->CopyHeight, &EndRow))
                return FALSE;
            if ((ULONGLONG)Cmd->DstHeight > EndRow)
                EndRow = (ULONGLONG)Cmd->DstHeight;
            if (!OldSafeMulU64((ULONGLONG)Cmd->DstPitchBytes, EndRow, &Span))
                return FALSE;

            if (Cmd->CopyHeight != 0UL && Cmd->CopyWidth != 0UL && EffBpp != 0UL)
            {
                ULONGLONG LastRow = (ULONGLONG)(ULONG)Cmd->DstY + (ULONGLONG)(Cmd->CopyHeight - 1UL);
                ULONGLONG LastRowOff = 0ULL;
                ULONGLONG EndX = 0ULL;
                ULONGLONG RowEndBytes = 0ULL;
                ULONGLONG ActualEnd = 0ULL;

                if (!OldSafeMulU64(LastRow, (ULONGLONG)Cmd->DstPitchBytes, &LastRowOff) ||
                    !OldSafeAddU64((ULONGLONG)(ULONG)Cmd->DstX, (ULONGLONG)Cmd->CopyWidth, &EndX) ||
                    !OldSafeMulU64(EndX, (ULONGLONG)EffBpp, &RowEndBytes) ||
                    !OldSafeAddU64(LastRowOff, RowEndBytes, &ActualEnd))
                {
                    return FALSE;
                }
                if (ActualEnd > Span)
                    Span = ActualEnd;
            }

            *OutSpan = Span;
            return TRUE;
        }
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->IndexBufferByteSize;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress))
    {
        *OutSpan = (Cmd->IndirectBufferByteSize != 0UL)
            ? (ULONGLONG)Cmd->IndirectBufferByteSize
            : 12ULL;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Vs.CodeSizeBytes;
        return TRUE;
    }

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Ps.CodeSizeBytes;
        return TRUE;
    }

    if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
    {
        if (RecordOffset == PS4_3D_POINT_GS_CODE_PATCH_OFFSET)
        {
            *OutSpan = (ULONGLONG)Cmd->PointGs.Gs.CodeSizeBytes;
            return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;
        }
        if (RecordOffset == PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET)
        {
            *OutSpan = (ULONGLONG)Cmd->PointGs.GsCopyVs.CodeSizeBytes;
            return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;
        }
        if (RecordOffset == PS4_3D_POINT_GS_RING_PATCH_OFFSET)
        {
            ULONG EsGsBytes, GsVsBytes, TotalBytes;
            if ((AllocationOffset & 0x1FFUL) != 0UL ||
                !Ps4WddmGeometryGsRingSizes(Ps4WddmPointGsInputVertices(Cmd),
                                            Cmd->PointGs.EsItemDwords,
                                            Cmd->PointGs.GsVertexDwords,
                                            Cmd->PointGs.MaxVertices,
                                            &EsGsBytes, &GsVsBytes, &TotalBytes) ||
                TotalBytes != Cmd->PointGs.RingBytes)
                return FALSE;
            *OutSpan = TotalBytes;
            return TRUE;
        }
    }

    if (OldTessPatchSpan(Cmd, RecordOffset, OutSpan))
        return *OutSpan != 0ULL && (AllocationOffset & 0xFFUL) == 0UL;

    if (RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress))
    {
        *OutSpan = (ULONGLONG)Cmd->Cs.CodeSizeBytes;
        return TRUE;
    }

    if (OldVbPatchIndex(Cmd, RecordOffset, &i))
    {
        *OutSpan = (ULONGLONG)Ps4WddmVb(Cmd, i)->ByteSize;
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, VsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_VS_CBS, &i))
    {
        *OutSpan = (ULONGLONG)Cmd->VsCbs[i].ByteSize;
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsCbs[0].Address),
                             sizeof(PS4_3D_BUFFER_BINDING), PS4_3D_MAX_PS_CBS, &i))
    {
        *OutSpan = (ULONGLONG)Cmd->PsCbs[i].ByteSize;
        return TRUE;
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_PS_SRVS, &i))
    {
        if (Ps4WddmIsMsaaSrv(&Cmd->PsSrvs[i]))
            return OldMsaaSrvPatchSpan(Cmd, &Cmd->PsSrvs[i], AllocationOffset, OutSpan);
        if (!Ps4WddmValidResourceMinLod(&Cmd->PsSrvs[i]))
            return FALSE;
        if (Cmd->PsSrvs[i].Format == PS4_3D_FMT_S8_UINT_IN_Y)
            return Ps4Gfx3dStencilSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
            return Ps4Gfx3dNativeMipsSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BC_1D) != 0UL)
            return Ps4Gfx3dBcTiledSrvSpan(Cmd, &Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIP2D) != 0UL)
            return Ps4Gfx3dNativeMip2dSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if (PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) && PS4_3D_SRV_IS_VOLUME(Cmd->PsSrvs[i].Flags))
            return Ps4Gfx3dVolumeSrvSpan(&Cmd->PsSrvs[i], OutSpan);
        if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0)
        {
            *OutSpan = (ULONGLONG)Cmd->PsSrvs[i].ByteSize;
            return TRUE;
        }
        else
        {
            ULONG HeightRows = Cmd->PsSrvs[i].Height;
            ULONG Slices = (Cmd->PsSrvs[i].DepthOrArray != 0UL)
                ? Cmd->PsSrvs[i].DepthOrArray
                : 1UL;
            ULONGLONG SliceBytes = 0ULL;
            ULONGLONG RectSpan = 0ULL;

            if (Ps4Gfx3dFormatIsBlockCompressed(Cmd->PsSrvs[i].Format))
                HeightRows = (HeightRows + 3UL) / 4UL;
            else if ((Cmd->PsSrvs[i].Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
                HeightRows = (HeightRows + 7UL) & ~7UL;
            if (HeightRows == 0UL)
                HeightRows = 1UL;

            /* The image descriptor never uses a pitch below the width. */
            ULONG WidthElems = Ps4Gfx3dFormatIsBlockCompressed(Cmd->PsSrvs[i].Format)
                ? (Cmd->PsSrvs[i].Width + 3UL) / 4UL
                : Cmd->PsSrvs[i].Width;
            ULONGLONG PitchBytes = max((ULONGLONG)Cmd->PsSrvs[i].PitchBytes,
                (ULONGLONG)WidthElems *
                    Ps4Gfx3dFormatBytesPerPixel(Cmd->PsSrvs[i].Format));

            if (!OldSafeMulU64(PitchBytes,
                               (ULONGLONG)Ps4WddmSliceRows(&Cmd->PsSrvs[i], HeightRows),
                               &SliceBytes) ||
                !OldSafeMulU64(SliceBytes,
                               (ULONGLONG)Slices,
                               &RectSpan))
            {
                return FALSE;
            }
            *OutSpan = ((ULONGLONG)Cmd->PsSrvs[i].ByteSize > RectSpan)
                ? (ULONGLONG)Cmd->PsSrvs[i].ByteSize
                : RectSpan;
            return TRUE;
        }
    }

    if (OldBindingPatchIndex(RecordOffset, FIELD_OFFSET(PS4_WDDM_3D_CMD, CsUavs[0].Address),
                             sizeof(PS4_3D_SRV_BINDING), PS4_3D_MAX_CS_UAVS, &i))
    {
        if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_NATIVE_MIPS) != 0UL)
            return FALSE;
        if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_BUFFER) != 0)
        {
            *OutSpan = (ULONGLONG)Cmd->CsUavs[i].ByteSize;
            return TRUE;
        }
        else
        {
            ULONG HeightRows = Cmd->CsUavs[i].Height;
            ULONG Slices = (Cmd->CsUavs[i].DepthOrArray != 0UL)
                ? Cmd->CsUavs[i].DepthOrArray
                : 1UL;
            ULONGLONG SliceBytes = 0ULL;
            ULONGLONG RectSpan = 0ULL;

            if (Ps4Gfx3dFormatIsBlockCompressed(Cmd->CsUavs[i].Format))
                HeightRows = (HeightRows + 3UL) / 4UL;
            else if ((Cmd->CsUavs[i].Flags & PS4_3D_SRV_FLAG_DEPTH_1D_TILED) != 0UL)
                HeightRows = (HeightRows + 7UL) & ~7UL;
            if (HeightRows == 0UL)
                HeightRows = 1UL;

            if (!OldSafeMulU64((ULONGLONG)Cmd->CsUavs[i].PitchBytes,
                               (ULONGLONG)Ps4WddmSliceRows(&Cmd->CsUavs[i], HeightRows),
                               &SliceBytes) ||
                !OldSafeMulU64(SliceBytes,
                               (ULONGLONG)Slices,
                               &RectSpan))
            {
                return FALSE;
            }
            *OutSpan = ((ULONGLONG)Cmd->CsUavs[i].ByteSize > RectSpan)
                ? (ULONGLONG)Cmd->CsUavs[i].ByteSize
                : RectSpan;
            return TRUE;
        }
    }

    return FALSE;
}

/* The checks of an allocation offset that Ps4RenderP43d had itself. */
static BOOLEAN
OldPatchSpan(
    const PS4_WDDM_3D_CMD *Cmd,
    UINT RecordOffset,
    ULONG AllocationOffset,
    PULONGLONG Span)
{
    if (!OldCompute3dPatchSpan(Cmd, RecordOffset, AllocationOffset, Span))
        return FALSE;
    if ((Cmd->Op == PS4_3D_OP_TIMESTAMP ||
         (Cmd->Op == PS4_3D_OP_DRAW &&
          (Cmd->DrawFlags & (PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_SO_STATS)) != 0)) &&
        RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress) && (AllocationOffset & 7U) != 0)
        return FALSE;
    if (Cmd->Op == PS4_3D_OP_REDUCE_OCCLUSION &&
        (AllocationOffset & ((RecordOffset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress)) ? 7U : 3U)))
        return FALSE;
    if (OldIsCsCounterPatchSlot(Cmd, RecordOffset) && (AllocationOffset & 3U) != 0)
        return FALSE;
    if (PS4_WDDM_3D_CMD_HAS_PREDICATE(Cmd) &&
        RecordOffset == PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(Cmd) &&
        (AllocationOffset & (sizeof(ULONG) - 1U)) != 0)
        return FALSE;
    return !PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(Cmd) ||
           RecordOffset != FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress) || (AllocationOffset & 7U) == 0;
}
