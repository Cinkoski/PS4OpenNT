/*
 * PROJECT:     PS4OpenNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Variable-length extension of the P43D command record
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

#include <ps4/ps4_wddm_3d.h>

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
 */

#define PS4_3D_EXT_MAGIC            0x54584534UL /* '4EXT' */
#define PS4_3D_EXT_STAGE_VS         0UL
#define PS4_3D_EXT_STAGE_PS         1UL
#define PS4_3D_EXT_STAGE_CS         2UL
#define PS4_3D_EXT_STAGES           3UL
#define PS4_3D_EXT_FIRST_SRV        16UL  /* Slots below this stay in the base record. */
#define PS4_3D_EXT_SRV_SLOTS        128UL
/* One section per extended slot is the most an ordered list can hold. */
#define PS4_3D_EXT_MAX_SECTIONS \
    (PS4_3D_EXT_STAGES * (PS4_3D_EXT_SRV_SLOTS - PS4_3D_EXT_FIRST_SRV))

typedef struct _PS4_3D_EXT_HEADER
{
    ULONG Magic;        /* PS4_3D_EXT_MAGIC */
    ULONG SectionCount; /* 1..PS4_3D_EXT_MAX_SECTIONS */
} PS4_3D_EXT_HEADER;

typedef struct _PS4_3D_EXT_SECTION
{
    ULONG Stage;        /* PS4_3D_EXT_STAGE_* */
    ULONG FirstSlot;    /* t# of the first entry */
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
    ULONG Size, Offset, i, PreviousStage = 0UL, NextSlot = PS4_3D_EXT_FIRST_SRV;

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

        /* A draw has VS and PS bindings, a dispatch only CS bindings. */
        if (Section->Reserved != 0UL || Section->Stage >= PS4_3D_EXT_STAGES ||
            (Cmd->Op == PS4_3D_OP_DISPATCH) != (Section->Stage == PS4_3D_EXT_STAGE_CS))
            return 0UL;
        if (i == 0UL || Section->Stage > PreviousStage)
            NextSlot = PS4_3D_EXT_FIRST_SRV;
        else if (Section->Stage < PreviousStage)
            return 0UL;
        if (Section->FirstSlot < NextSlot || Section->FirstSlot >= PS4_3D_EXT_SRV_SLOTS ||
            Section->Count == 0UL ||
            Section->Count > PS4_3D_EXT_SRV_SLOTS - Section->FirstSlot ||
            Section->Count > (Size - Offset) / sizeof(PS4_3D_SRV_BINDING))
            return 0UL;

        PreviousStage = Section->Stage;
        NextSlot = Section->FirstSlot + Section->Count;
        Offset += Section->Count * (ULONG)sizeof(PS4_3D_SRV_BINDING);
    }
    return Offset == Size ? Size : 0UL;
}
