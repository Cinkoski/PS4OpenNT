/*
 * PROJECT:     PS4OpenNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Variable-length extension of the P43D command record
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

#include <ps4/ps4_3d_srv_table.h>
#include <ps4/ps4_wddm_3d.h>
#include <ps4/ps4_formats.h>
#include <ps4/ps4gfx7_mip.h>

/*
 * A record is the fixed PS4_WDDM_3D_CMD, optionally followed by an extension
 * that carries only the bindings the base record has no room for. Cmd->Size
 * covers both, so a plain draw stays sizeof(PS4_WDDM_3D_CMD) bytes and a
 * driver that predates the extension rejects extended records by their size.
 *
 *   PS4_WDDM_3D_CMD
 *   PS4_3D_EXT_HEADER
 *   { PS4_3D_EXT_SECTION, PS4_3D_SRV_BINDING[Count] } x SectionCount
 *
 * Sections are contiguous and ordered by (Stage, FirstSlot) without overlap.
 * Slots are the table slots of ps4_3d_srv_table.h, not t# registers. An entry
 * whose Address is 0 leaves its slot unbound.
 *
 * PS and CS sections carry slots 16..127; PsSrvs still holds slots 0..15. A VS
 * section gives the vertex shader a private table: VS sections then carry all
 * its SRVs, and PsSrvs belongs to the PS alone. GS, HS and DS sections carry
 * slots that the binding map of the stage does not fill.
 *
 * The SCRATCH section of a draw or a dispatch holds one entry, the ring that
 * its shaders spill registers to: Address, ByteSize, Flags = BUFFER, and Width
 * as the bytes of one wave, which all stages of the record share.
 *
 * The PS_UAV section of a draw holds the output-merger UAVs. Its slots are the
 * u# registers 0..7 of the pixel shader. Each entry with an address passes
 * Ps4WddmValidPsUav; an unbound one reads zero and drops writes. Its flags are
 * PS4_3D_PS_UAV_NULL_IMAGE if the shader declares a texture, and 0 otherwise.
 * Slot PS4_3D_PS_UAV_COUNTER_SLOT(u) holds the hidden counter of u#, a raw
 * buffer of PS4_3D_CS_COUNTER_BYTES.
 */

#define PS4_3D_EXT_MAGIC            0x54584534UL /* '4EXT' */
#define PS4_3D_EXT_STAGE_VS         0UL
#define PS4_3D_EXT_STAGE_PS         1UL
#define PS4_3D_EXT_STAGE_CS         2UL
#define PS4_3D_EXT_STAGE_GS         3UL
#define PS4_3D_EXT_STAGE_HS         4UL
#define PS4_3D_EXT_STAGE_DS         5UL
#define PS4_3D_EXT_STAGE_SCRATCH    6UL
#define PS4_3D_EXT_STAGE_PS_UAV     7UL
#define PS4_3D_EXT_STAGES           8UL
#define PS4_3D_EXT_SRV_SLOTS        PS4_3D_SRV_SLOTS
#define PS4_3D_PS_UAV_COUNTER_SLOT(Uav) (PS4_3D_MAX_CS_UAVS + (Uav))
#define PS4_3D_PS_UAV_SLOTS         PS4_3D_PS_UAV_COUNTER_SLOT(PS4_3D_MAX_CS_UAVS)
#define PS4_3D_EXT_FIRST_SRV(Stage) \
    ((Stage) == PS4_3D_EXT_STAGE_PS || (Stage) == PS4_3D_EXT_STAGE_CS ? PS4_3D_SRV_BASE_SLOTS : 0UL)
#define PS4_3D_EXT_STAGE_SLOTS(Stage) \
    ((Stage) == PS4_3D_EXT_STAGE_SCRATCH ? 1UL : \
     (Stage) == PS4_3D_EXT_STAGE_PS_UAV ? PS4_3D_PS_UAV_SLOTS : PS4_3D_EXT_SRV_SLOTS)
/* One section per slot of the five draw stages, the ring and the UAVs is the most a list can hold. */
#define PS4_3D_EXT_MAX_SECTIONS \
    (4UL * PS4_3D_SRV_SLOTS + PS4_3D_SRV_EXT_SLOTS + 1UL + PS4_3D_PS_UAV_SLOTS)

#define PS4_3D_RSRC2_SCRATCH_EN     1UL /* Bit 0 of PGM_RSRC2 in every stage. */
/* WAVESIZE has 13 bits and counts KiB. */
#define PS4_3D_SCRATCH_WAVE_ALIGN   1024UL
#define PS4_3D_SCRATCH_MAX_WAVE     (0x1FFFUL * PS4_3D_SCRATCH_WAVE_ALIGN)
/* A dispatch needs the waves of one thread group, 1024 threads, at the same time. */
#define PS4_3D_SCRATCH_MIN_WAVES    16UL
/* 32 per compute unit is all that the SPI keeps in flight. */
#define PS4_3D_SCRATCH_MAX_WAVES    (32UL * 18UL)

typedef struct _PS4_3D_EXT_HEADER
{
    ULONG Magic;        /* PS4_3D_EXT_MAGIC */
    ULONG SectionCount; /* 1..PS4_3D_EXT_MAX_SECTIONS */
} PS4_3D_EXT_HEADER;

typedef struct _PS4_3D_EXT_SECTION
{
    ULONG Stage;        /* PS4_3D_EXT_STAGE_* */
    ULONG FirstSlot;    /* table slot of the first entry */
    ULONG Count;        /* PS4_3D_SRV_BINDING entries that follow */
    ULONG Reserved;     /* Must be zero; keeps the entries 8-byte aligned. */
} PS4_3D_EXT_SECTION;

/*
 * Returns the validated size of the record at Cmd, or 0 if it is malformed or
 * does not fit in Available bytes. Cmd must be an 8-byte aligned buffer that
 * cannot change concurrently (a kernel copy, never the user-mode mapping).
 * Binding contents and patched addresses are the caller's to validate.
 */
static __inline ULONG
Ps4WddmRecordSize(const PS4_WDDM_3D_CMD *Cmd, ULONG Available)
{
    const UCHAR *Base = (const UCHAR *)Cmd;
    const PS4_3D_EXT_HEADER *Header;
    ULONG Size, Offset, i, PreviousStage = 0UL, NextSlot = 0UL;

    if (Available < sizeof(*Cmd))
        return 0UL;
    Size = Cmd->Size;
    if (Size == sizeof(*Cmd))
        return Size;
    if (Size > Available || (Size & 7UL) != 0UL ||
        Size < sizeof(*Cmd) + sizeof(*Header) ||
        (Cmd->Op != PS4_3D_OP_DRAW && Cmd->Op != PS4_3D_OP_DISPATCH))
        return 0UL;

    Header = (const PS4_3D_EXT_HEADER *)(Base + sizeof(*Cmd));
    if (Header->Magic != PS4_3D_EXT_MAGIC || Header->SectionCount == 0UL ||
        Header->SectionCount > PS4_3D_EXT_MAX_SECTIONS)
        return 0UL;

    Offset = (ULONG)(sizeof(*Cmd) + sizeof(*Header));
    for (i = 0; i < Header->SectionCount; ++i)
    {
        const PS4_3D_EXT_SECTION *Section;

        if (Size - Offset < sizeof(*Section))
            return 0UL;
        Section = (const PS4_3D_EXT_SECTION *)(Base + Offset);
        Offset += (ULONG)sizeof(*Section);

        /* A dispatch has only CS bindings, a draw those of every other stage. */
        if (Section->Reserved != 0UL || Section->Stage >= PS4_3D_EXT_STAGES ||
            (Section->Stage != PS4_3D_EXT_STAGE_SCRATCH &&
             (Cmd->Op == PS4_3D_OP_DISPATCH) != (Section->Stage == PS4_3D_EXT_STAGE_CS)))
            return 0UL;
        if (i == 0UL || Section->Stage > PreviousStage)
            NextSlot = PS4_3D_EXT_FIRST_SRV(Section->Stage);
        else if (Section->Stage < PreviousStage)
            return 0UL;
        if (Section->FirstSlot < NextSlot ||
            Section->FirstSlot >= PS4_3D_EXT_STAGE_SLOTS(Section->Stage) ||
            Section->Count == 0UL ||
            Section->Count > PS4_3D_EXT_STAGE_SLOTS(Section->Stage) - Section->FirstSlot ||
            Section->Count > (Size - Offset) / sizeof(PS4_3D_SRV_BINDING))
            return 0UL;

        PreviousStage = Section->Stage;
        NextSlot = Section->FirstSlot + Section->Count;
        Offset += Section->Count * (ULONG)sizeof(PS4_3D_SRV_BINDING);
    }
    return Offset == Size ? Size : 0UL;
}

/* The remaining helpers need a record that Ps4WddmRecordSize accepted. */
#define PS4_WDDM_3D_CMD_HAS_EXT(Cmd) ((Cmd)->Size > sizeof(PS4_WDDM_3D_CMD))

static __inline const PS4_3D_EXT_SECTION *
Ps4WddmFirstExtSection(const PS4_WDDM_3D_CMD *Cmd)
{
    if (!PS4_WDDM_3D_CMD_HAS_EXT(Cmd))
        return (const PS4_3D_EXT_SECTION *)0;
    return (const PS4_3D_EXT_SECTION *)
        ((const UCHAR *)Cmd + sizeof(*Cmd) + sizeof(PS4_3D_EXT_HEADER));
}

static __inline const PS4_3D_EXT_SECTION *
Ps4WddmNextExtSection(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_EXT_SECTION *Section)
{
    const UCHAR *Next = (const UCHAR *)(Section + 1) +
                        Section->Count * sizeof(PS4_3D_SRV_BINDING);

    return Next < (const UCHAR *)Cmd + Cmd->Size ? (const PS4_3D_EXT_SECTION *)Next :
                                                 (const PS4_3D_EXT_SECTION *)0;
}

static __inline const PS4_3D_SRV_BINDING *
Ps4WddmExtSrvs(const PS4_3D_EXT_SECTION *Section)
{
    return (const PS4_3D_SRV_BINDING *)(Section + 1);
}

static __inline BOOLEAN
Ps4WddmHasExtStage(const PS4_WDDM_3D_CMD *Cmd, ULONG Stage)
{
    const PS4_3D_EXT_SECTION *Section;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
        if (Section->Stage == Stage)
            return TRUE;
    return FALSE;
}

/* The scratch ring of the record, or NULL. */
static __inline const PS4_3D_SRV_BINDING *
Ps4WddmScratchRing(const PS4_WDDM_3D_CMD *Cmd)
{
    const PS4_3D_EXT_SECTION *Section;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
        if (Section->Stage == PS4_3D_EXT_STAGE_SCRATCH)
            return Ps4WddmExtSrvs(Section);
    return (const PS4_3D_SRV_BINDING *)0;
}

/* Whether the record has any SRV section. They come before the other ones. */
static __inline BOOLEAN
Ps4WddmHasExtSrvs(const PS4_WDDM_3D_CMD *Cmd)
{
    const PS4_3D_EXT_SECTION *Section = Ps4WddmFirstExtSection(Cmd);

    return Section && Section->Stage < PS4_3D_EXT_STAGE_SCRATCH;
}

/* Whether the pixel shader of the record has UAVs. */
static __inline BOOLEAN
Ps4WddmHasPsUavs(const PS4_WDDM_3D_CMD *Cmd)
{
    return Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_PS_UAV);
}

/*
 * Whether a pixel shader can have the UAV at Address, which may also be the offset in an
 * allocation. Span receives the bytes from there on that the view covers. Images are single
 * levels with linear rows, as the resources of ps4d3d11.dll are.
 */
static __inline BOOLEAN
Ps4WddmValidPsUav(const PS4_3D_SRV_BINDING *Uav, ULONGLONG Address, ULONGLONG *Span)
{
    const PS4_FORMAT_INFO *Format = Ps4FormatInfo(Uav->Format);
    const ULONG Dim = PS4_3D_SRV_FLAG_GET_DIM(Uav->Flags);
    /* The formats that buffers have, too, except those with three words. */
    const BOOLEAN Typed = (Format->Flags & (PS4_FMT_BUFFER | PS4_FMT_EXTRA)) == PS4_FMT_BUFFER;
    ULONGLONG Rows;

    *Span = Uav->ByteSize;
    if (Uav->MipLevels != 1UL || Uav->Width == 0UL || Uav->Height == 0UL || Uav->DepthOrArray == 0UL)
        return FALSE;

    if ((Uav->Flags & PS4_3D_SRV_FLAG_BUFFER) != 0UL)
    {
        if (Uav->Height != 1UL || Uav->DepthOrArray != 1UL ||
            (ULONGLONG)Uav->Width * Uav->PitchBytes != Uav->ByteSize)
            return FALSE;
        switch (Uav->Flags)
        {
            case PS4_3D_SRV_FLAG_BUFFER:
                return Uav->PitchBytes == 4UL && Uav->Format == PS4_3D_FMT_R32_UINT && (Address & 3ULL) == 0ULL;
            case PS4_3D_SRV_FLAG_BUFFER | PS4_3D_PS_UAV_FLAG_STRUCTURED:
                return Uav->Format == PS4_3D_FMT_R32_UINT && (Address & 3ULL) == 0ULL &&
                       Uav->PitchBytes >= 4UL && Uav->PitchBytes <= 2048UL && (Uav->PitchBytes & 3UL) == 0UL;
            case PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER:
                return Typed && Uav->PitchBytes == Format->Bytes &&
                       (Address & (Format->Bytes < 4U ? Format->Bytes - 1ULL : 3ULL)) == 0ULL;
            default:
                return FALSE;
        }
    }

    if ((Uav->Flags & ~(PS4_3D_SRV_FLAG_DIM_MASK | PS4_3D_SRV_FLAG_PADDED_ROWS)) != 0UL ||
        Dim > PS4_3D_SRV_DIM_3D || (Address & 255ULL) != 0ULL || !Typed ||
        ((Dim == PS4_3D_SRV_DIM_1D || Dim == PS4_3D_SRV_DIM_1D_ARRAY) && Uav->Height != 1UL) ||
        ((Dim == PS4_3D_SRV_DIM_1D || Dim == PS4_3D_SRV_DIM_2D) && Uav->DepthOrArray != 1UL) ||
        Uav->Height > PS4_GFX7_MIP_MAX_DIM || Uav->DepthOrArray > PS4_GFX7_MIP_MAX_SLICES ||
        Uav->PitchBytes % Format->Bytes != 0UL || Uav->PitchBytes / Format->Bytes < Uav->Width ||
        Uav->PitchBytes / Format->Bytes > PS4_GFX7_MIP_MAX_DIM ||
        !Ps4Gfx7LinearAligned(Uav->PitchBytes / Format->Bytes, Format->Bytes))
        return FALSE;
    Rows = (ULONGLONG)Ps4WddmSliceRows(Uav, Uav->Height) * Uav->DepthOrArray;
    if (Rows * Uav->PitchBytes > *Span)
        *Span = Rows * Uav->PitchBytes;
    return TRUE;
}

static __inline BOOLEAN
Ps4WddmValidScratchRing(const PS4_3D_SRV_BINDING *Ring)
{
    return Ring->Flags == PS4_3D_SRV_FLAG_BUFFER && Ring->Format == 0UL && Ring->Height == 0UL &&
           Ring->PitchBytes == 0UL && Ring->DepthOrArray == 0UL && Ring->MipLevels == 0UL &&
           Ring->Width != 0UL && Ring->Width <= PS4_3D_SCRATCH_MAX_WAVE &&
           (Ring->Width & (PS4_3D_SCRATCH_WAVE_ALIGN - 1UL)) == 0UL &&
           Ring->ByteSize / Ring->Width >= PS4_3D_SCRATCH_MIN_WAVES;
}

/* Whether a shader of the record has SCRATCH_EN set. */
static __inline BOOLEAN
Ps4WddmUsesScratch(const PS4_WDDM_3D_CMD *Cmd)
{
    ULONG Rsrc2;

    if (Cmd->Op == PS4_3D_OP_DISPATCH)
        Rsrc2 = Cmd->Cs.PgmRsrc2;
    else if (Cmd->Op == PS4_3D_OP_DRAW || Cmd->Op == PS4_3D_OP_BO_PROG_DRAW)
    {
        Rsrc2 = Cmd->Vs.PgmRsrc2 | Cmd->Ps.PgmRsrc2;
        if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
            Rsrc2 |= Cmd->PointGs.Gs.PgmRsrc2 | Cmd->PointGs.GsCopyVs.PgmRsrc2;
        else if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent)
            Rsrc2 |= Cmd->GsSo.Geometry.Gs.PgmRsrc2 | Cmd->GsSo.Geometry.GsCopyVs.PgmRsrc2;
        if (PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
            Rsrc2 |= Ps4WddmTess(Cmd)->Hs.PgmRsrc2 | Ps4WddmTess(Cmd)->Ds.PgmRsrc2;
    }
    else
        return FALSE;
    return (Rsrc2 & PS4_3D_RSRC2_SCRATCH_EN) != 0UL;
}

/* The extension binding whose Address field is at RecordOffset, or NULL. */
static __inline const PS4_3D_SRV_BINDING *
Ps4WddmExtSrvPatchTarget(const PS4_WDDM_3D_CMD *Cmd, ULONG RecordOffset)
{
    const PS4_3D_EXT_SECTION *Section;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
    {
        const PS4_3D_SRV_BINDING *Srvs = Ps4WddmExtSrvs(Section);
        ULONG First = (ULONG)((const UCHAR *)Srvs - (const UCHAR *)Cmd);

        if (RecordOffset < First)
            return (const PS4_3D_SRV_BINDING *)0;
        if (RecordOffset - First < Section->Count * sizeof(*Srvs))
        {
            RecordOffset -= First;
            return RecordOffset % sizeof(*Srvs) == FIELD_OFFSET(PS4_3D_SRV_BINDING, Address) ?
                       &Srvs[RecordOffset / sizeof(*Srvs)] : (const PS4_3D_SRV_BINDING *)0;
        }
    }
    return (const PS4_3D_SRV_BINDING *)0;
}

/* Whether the binding, a result of Ps4WddmExtSrvPatchTarget, is a pixel UAV. */
static __inline BOOLEAN
Ps4WddmIsExtPsUav(const PS4_WDDM_3D_CMD *Cmd, const PS4_3D_SRV_BINDING *Binding)
{
    const PS4_3D_EXT_SECTION *Section;

    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
        if (Section->Stage == PS4_3D_EXT_STAGE_PS_UAV)
            return Binding >= Ps4WddmExtSrvs(Section); /* The last stage of the list. */
    return FALSE;
}

/*
 * Extended draws keep to the record layouts whose tables lie below
 * PS4_3D_SRV_EXT_BASE and whose stages take the standard table pointers, and
 * to tessellation draws. The stream output, draw auto and private VS
 * SRV layouts take no SRV sections. Every layout takes the scratch ring,
 * whose descriptor has its own place in each table. A shader that enables
 * scratch would wait forever for a wave slot without a ring. Every layout with
 * a pixel shader takes the PS_UAV section, whose table no layout uses.
 */
static __inline BOOLEAN
Ps4WddmValidExtLayout(const PS4_WDDM_3D_CMD *Cmd)
{
    ULONG Layout = PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd);
    const PS4_3D_SRV_BINDING *Scratch = Ps4WddmScratchRing(Cmd);

    if (Scratch ? !Ps4WddmValidScratchRing(Scratch) : Ps4WddmUsesScratch(Cmd))
        return FALSE;
    if (Ps4WddmHasPsUavs(Cmd) && Cmd->Ps.CodeSizeBytes == 0UL)
        return FALSE;
    if (!Ps4WddmHasExtSrvs(Cmd))
        return TRUE;
    if (Layout != PS4_WDDM_3D_CMD_VERSION && !PS4_WDDM_3D_CMD_HAS_MRT(Cmd) &&
        !PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(Cmd) && !PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) &&
        !PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(Cmd) && !PS4_WDDM_3D_CMD_HAS_TESS(Cmd))
        return FALSE;
    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd))
        return FALSE;
    if ((Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_HS) &&
         (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd) || (Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_HS_TABLE) == 0UL)) ||
        (Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_DS) &&
         (!PS4_WDDM_3D_CMD_HAS_TESS(Cmd) || (Ps4WddmTess(Cmd)->Flags & PS4_3D_TESS_DS_TABLE) == 0UL)))
        return FALSE;
    return !Ps4WddmHasExtStage(Cmd, PS4_3D_EXT_STAGE_GS) || Ps4WddmDrawUsesGsTable(Cmd);
}
