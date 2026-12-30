/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     P43D variable-length record validation
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRUE true
#define FALSE false
#define FIELD_OFFSET(type, member) offsetof(type, member)
typedef bool BOOL, BOOLEAN;
typedef int32_t LONG;
typedef uint32_t ULONG, UINT;
typedef uint64_t ULONGLONG;
typedef uint8_t UCHAR;

#include <ps4/ps4_wddm_3d_ext.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

#define CAPACITY 65536U

typedef struct
{
    ULONG Stage, FirstSlot, Count;
} SECTION;

static ULONG
Build(UCHAR *Buffer, ULONG Op, const SECTION *Sections, ULONG SectionCount)
{
    PS4_WDDM_3D_CMD *Cmd = (PS4_WDDM_3D_CMD *)Buffer;
    PS4_3D_EXT_HEADER *Header;
    ULONG Offset = sizeof(*Cmd), i;

    memset(Buffer, 0, CAPACITY);
    Cmd->Op = Op;
    if (SectionCount != 0)
    {
        Header = (PS4_3D_EXT_HEADER *)(Buffer + Offset);
        Header->Magic = PS4_3D_EXT_MAGIC;
        Header->SectionCount = SectionCount;
        Offset += sizeof(*Header);
    }
    for (i = 0; i < SectionCount; ++i)
    {
        PS4_3D_EXT_SECTION *Section = (PS4_3D_EXT_SECTION *)(Buffer + Offset);

        Section->Stage = Sections[i].Stage;
        Section->FirstSlot = Sections[i].FirstSlot;
        Section->Count = Sections[i].Count;
        Offset += sizeof(*Section) + Sections[i].Count * sizeof(PS4_3D_SRV_BINDING);
    }
    Cmd->Size = Offset;
    return Offset;
}

static ULONG
Check(UCHAR *Buffer, ULONG Op, const SECTION *Sections, ULONG SectionCount)
{
    Build(Buffer, Op, Sections, SectionCount);
    return Ps4WddmRecordSize((const PS4_WDDM_3D_CMD *)Buffer, CAPACITY);
}

/* The ring that spilled registers go to: any draw or dispatch layout may carry it. */
static void
CheckScratch(UCHAR *Buffer)
{
    static const ULONG Layouts[] = {
        PS4_WDDM_3D_CMD_VERSION, PS4_WDDM_3D_CMD_VERSION_MRT, PS4_WDDM_3D_CMD_VERSION_VS_SRVS,
        PS4_WDDM_3D_CMD_VERSION_SO, PS4_WDDM_3D_CMD_VERSION_SO_SLOTS, PS4_WDDM_3D_CMD_VERSION_PS_UAVS,
        PS4_WDDM_3D_CMD_VERSION_GS_SO, PS4_WDDM_3D_CMD_VERSION_TESS, PS4_WDDM_3D_CMD_VERSION_TESS_SO};
    const SECTION Alone[] = {{PS4_3D_EXT_STAGE_SCRATCH, 0, 1}};
    const SECTION Behind[] = {{PS4_3D_EXT_STAGE_PS, 16, 1}, {PS4_3D_EXT_STAGE_SCRATCH, 0, 1}};
    const SECTION Before[] = {{PS4_3D_EXT_STAGE_SCRATCH, 0, 1}, {PS4_3D_EXT_STAGE_PS, 16, 1}};
    const SECTION Compute[] = {{PS4_3D_EXT_STAGE_CS, 20, 4}, {PS4_3D_EXT_STAGE_SCRATCH, 0, 1}};
    const SECTION Slot[] = {{PS4_3D_EXT_STAGE_SCRATCH, 1, 1}};
    const SECTION Two[] = {{PS4_3D_EXT_STAGE_SCRATCH, 0, 2}};
    PS4_WDDM_3D_CMD *Cmd = (PS4_WDDM_3D_CMD *)Buffer;
    PS4_3D_SRV_BINDING *Ring;
    ULONG i;

    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Alone, 1) != 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Before, 2) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Slot, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Two, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_CLEAR_RTV, Alone, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, Alone, 1) != 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, Compute, 2) != 0);
    CHECK(Ps4WddmHasExtSrvs(Cmd) && Ps4WddmScratchRing(Cmd));
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Behind, 2) != 0);
    CHECK(Ps4WddmHasExtSrvs(Cmd) && Ps4WddmScratchRing(Cmd));

    Build(Buffer, PS4_3D_OP_DRAW, Alone, 1);
    CHECK(!Ps4WddmHasExtSrvs(Cmd));
    Ring = (PS4_3D_SRV_BINDING *)Ps4WddmScratchRing(Cmd);
    CHECK(Ring && Ps4WddmExtSrvPatchTarget(Cmd, (ULONG)((UCHAR *)&Ring->Address - Buffer)) == Ring);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Ring->Flags = PS4_3D_SRV_FLAG_BUFFER;
    Ring->Width = 3 * 1024;
    Ring->ByteSize = 16 * 3 * 1024;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->Ps.PgmRsrc2 = 1;
    for (i = 0; i < sizeof(Layouts) / sizeof(Layouts[0]); ++i)
    {
        Cmd->Version = Layouts[i];
        CHECK(Ps4WddmValidExtLayout(Cmd));
    }
    Ring->ByteSize -= 1;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Ring->ByteSize = 0xFFFFFFFF;
    Ring->Width = 3 * 1024 + 4;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Ring->Width = 0x1FFF * 1024;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Ring->Width += 1024;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Ring->Width = 0;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Ring->Width = 1024;
    Ring->Flags = 0;
    CHECK(!Ps4WddmValidExtLayout(Cmd));

    /* A stage that enables scratch needs the ring. */
    Build(Buffer, PS4_3D_OP_DRAW, NULL, 0);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd->Vs.PgmRsrc2 = 0x20;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->Vs.PgmRsrc2 = 0x21;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Cmd->Vs.PgmRsrc2 = 0x20;
    Cmd->Ps.PgmRsrc2 = 0x21;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Cmd->Ps.PgmRsrc2 = 0x20;
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->PointGs.Gs.PgmRsrc2 = 1;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Build(Buffer, PS4_3D_OP_DRAW, NULL, 0);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_GS_SO;
    Cmd->GsSo.Geometry.Gs.PgmRsrc2 = 1;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->GsSo.GeometryPresent = 1;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    for (i = 0; i < 2; ++i)
    {
        Build(Buffer, PS4_3D_OP_DRAW, NULL, 0);
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
        CHECK(Ps4WddmValidExtLayout(Cmd));
        if (i)
            Cmd->Tess.Hs.PgmRsrc2 = 0xA1;
        else
            Cmd->Tess.Ds.PgmRsrc2 = 0xA1;
        CHECK(!Ps4WddmValidExtLayout(Cmd));
    }
    Build(Buffer, PS4_3D_OP_DISPATCH, NULL, 0);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->Cs.PgmRsrc2 = 1;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
}

/* The UAVs of a pixel shader: any draw layout with a pixel shader may carry them. */
static void
CheckPixelUavs(UCHAR *Buffer)
{
    static const ULONG Layouts[] = {
        PS4_WDDM_3D_CMD_VERSION, PS4_WDDM_3D_CMD_VERSION_MRT, PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS,
        PS4_WDDM_3D_CMD_VERSION_VS_SRVS, PS4_WDDM_3D_CMD_VERSION_GS_SO, PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO,
        PS4_WDDM_3D_CMD_VERSION_TESS, PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT};
    const SECTION All[] = {{PS4_3D_EXT_STAGE_PS_UAV, 0, 8}};
    const SECTION Behind[] = {{PS4_3D_EXT_STAGE_PS, 16, 1}, {PS4_3D_EXT_STAGE_SCRATCH, 0, 1},
                              {PS4_3D_EXT_STAGE_PS_UAV, 1, 1}, {PS4_3D_EXT_STAGE_PS_UAV, 7, 1}};
    const SECTION Before[] = {{PS4_3D_EXT_STAGE_PS_UAV, 0, 1}, {PS4_3D_EXT_STAGE_SCRATCH, 0, 1}};
    const SECTION Past[] = {{PS4_3D_EXT_STAGE_PS_UAV, 7, 2}};
    const SECTION Slot[] = {{PS4_3D_EXT_STAGE_PS_UAV, 8, 1}};
    PS4_WDDM_3D_CMD *Cmd = (PS4_WDDM_3D_CMD *)Buffer;
    const PS4_3D_EXT_SECTION *Section;
    ULONG i;

    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Before, 2) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Past, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Slot, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, All, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Behind, 4) != 0);
    CHECK(Ps4WddmHasExtSrvs(Cmd) && Ps4WddmScratchRing(Cmd) && Ps4WddmHasPsUavs(Cmd));
    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
        CHECK(Ps4WddmIsExtPsUav(Cmd, Ps4WddmExtSrvs(Section)) == (Section->Stage == PS4_3D_EXT_STAGE_PS_UAV));

    CHECK(Check(Buffer, PS4_3D_OP_DRAW, All, 1) != 0);
    CHECK(!Ps4WddmHasExtSrvs(Cmd) && !Ps4WddmScratchRing(Cmd) && Ps4WddmHasPsUavs(Cmd));
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(!Ps4WddmValidExtLayout(Cmd)); /* No pixel shader. */
    Cmd->Ps.CodeSizeBytes = 4;
    for (i = 0; i < sizeof(Layouts) / sizeof(Layouts[0]); ++i)
    {
        Cmd->Version = Layouts[i];
        CHECK(Ps4WddmValidExtLayout(Cmd));
    }
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_PS_UAVS; /* Has them in the record. */
    CHECK(!Ps4WddmValidExtLayout(Cmd));
}

int
main(void)
{
    static ULONGLONG Storage[CAPACITY / sizeof(ULONGLONG)];
    UCHAR *Buffer = (UCHAR *)Storage;
    PS4_WDDM_3D_CMD *Cmd = (PS4_WDDM_3D_CMD *)Buffer;
    const SECTION Draw[] = {
        {PS4_3D_EXT_STAGE_VS, 16, 1}, {PS4_3D_EXT_STAGE_VS, 127, 1},
        {PS4_3D_EXT_STAGE_PS, 16, 112}};
    const SECTION Compute[] = {{PS4_3D_EXT_STAGE_CS, 20, 4}};
    const SECTION Overlap[] = {{PS4_3D_EXT_STAGE_PS, 16, 4}, {PS4_3D_EXT_STAGE_PS, 19, 1}};
    const SECTION Unordered[] = {{PS4_3D_EXT_STAGE_PS, 16, 1}, {PS4_3D_EXT_STAGE_VS, 16, 1}};
    const SECTION Low[] = {{PS4_3D_EXT_STAGE_PS, 15, 1}};
    const SECTION Past[] = {{PS4_3D_EXT_STAGE_PS, 127, 2}};
    const SECTION Empty[] = {{PS4_3D_EXT_STAGE_PS, 16, 0}};
    const SECTION Stage[] = {{PS4_3D_EXT_STAGES, 16, 1}};
    const SECTION Private[] = {
        {PS4_3D_EXT_STAGE_VS, 0, 2}, {PS4_3D_EXT_STAGE_PS, 16, 1}, {PS4_3D_EXT_STAGE_GS, 0, 1}};
    const SECTION Tess[] = {
        {PS4_3D_EXT_STAGE_VS, 0, 1}, {PS4_3D_EXT_STAGE_HS, 3, 1}, {PS4_3D_EXT_STAGE_DS, 0, 1},
        {PS4_3D_EXT_STAGE_DS, 16, 112}};
    const PS4_3D_EXT_SECTION *Section;
    ULONG Size, First, i, Seed = 1;

    CHECK(sizeof(PS4_WDDM_3D_CMD) == 4376);
    CHECK(sizeof(PS4_3D_EXT_HEADER) == 8 && sizeof(PS4_3D_EXT_SECTION) == 16);
    CHECK((sizeof(PS4_3D_SRV_BINDING) & 7) == 0);

    CHECK(Check(Buffer, PS4_3D_OP_DRAW, NULL, 0) == sizeof(*Cmd));
    Size = Check(Buffer, PS4_3D_OP_DRAW, Draw, 3);
    CHECK(Size == Cmd->Size && Size > sizeof(*Cmd));
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, Compute, 1) != 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Compute, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, Draw, 3) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_CLEAR_RTV, Draw, 3) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Overlap, 2) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Unordered, 2) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Low, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Past, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Empty, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Stage, 1) == 0);
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Private, 3) != 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, &Private[2], 1) == 0);

    /* Walk the sections and map patch offsets back to their bindings. */
    Build(Buffer, PS4_3D_OP_DRAW, Private, 3);
    Section = Ps4WddmFirstExtSection(Cmd);
    for (i = 0; i < 3; ++i)
    {
        CHECK(Section && Section->Stage == Private[i].Stage && Section->Count == Private[i].Count);
        First = (ULONG)((const UCHAR *)Ps4WddmExtSrvs(Section) - Buffer);
        CHECK(Ps4WddmExtSrvPatchTarget(Cmd, First) == Ps4WddmExtSrvs(Section));
        CHECK(!Ps4WddmExtSrvPatchTarget(Cmd, First - 8) && !Ps4WddmExtSrvPatchTarget(Cmd, First + 8));
        Section = Ps4WddmNextExtSection(Cmd, Section);
    }
    CHECK(!Section && !Ps4WddmExtSrvPatchTarget(Cmd, Cmd->Size));
    CHECK(!Ps4WddmExtSrvPatchTarget(Cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, PsSrvs[0].Address)));

    /* Layouts whose tables move or whose tail is shared stay fixed-size. */
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(!Ps4WddmValidExtLayout(Cmd)); /* GS section without a GS */
    Build(Buffer, PS4_3D_OP_DRAW, Private, 2);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_PS_UAVS;
    CHECK(!Ps4WddmValidExtLayout(Cmd));

    /* HS and DS sections need a tessellation draw whose stage reads a table. */
    CHECK(Check(Buffer, PS4_3D_OP_DRAW, Tess, 4) != 0);
    CHECK(Check(Buffer, PS4_3D_OP_DISPATCH, &Tess[1], 1) == 0);
    Build(Buffer, PS4_3D_OP_DRAW, Tess, 4);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(!Ps4WddmValidExtLayout(Cmd));
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    for (i = 0; i < 4; ++i)
    {
        Cmd->Tess.Flags = i * PS4_3D_TESS_HS_TABLE;
        CHECK(Ps4WddmValidExtLayout(Cmd) == (Cmd->Tess.Flags == PS4_3D_TESS_TABLES));
    }
    Build(Buffer, PS4_3D_OP_DRAW, Tess, 1);
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    Cmd->Tess.Flags = 0;
    CHECK(Ps4WddmValidExtLayout(Cmd));
    CHECK(!Ps4WddmFirstExtSection((Cmd->Size = sizeof(*Cmd), Cmd)));

    CheckScratch(Buffer);
    CheckPixelUavs(Buffer);

    /* Truncated, padded and misaligned sizes. */
    Size = Build(Buffer, PS4_3D_OP_DRAW, Draw, 3);
    CHECK(Ps4WddmRecordSize(Cmd, Size - 1) == 0);
    CHECK(Ps4WddmRecordSize(Cmd, sizeof(*Cmd) - 1) == 0);
    Cmd->Size = Size - 8;
    CHECK(Ps4WddmRecordSize(Cmd, CAPACITY) == 0);
    Cmd->Size = Size + 8;
    CHECK(Ps4WddmRecordSize(Cmd, CAPACITY) == 0);
    Cmd->Size = sizeof(*Cmd) + 4;
    CHECK(Ps4WddmRecordSize(Cmd, CAPACITY) == 0);
    Cmd->Size = sizeof(*Cmd) - 8;
    CHECK(Ps4WddmRecordSize(Cmd, CAPACITY) == 0);

    /* Corrupt random extension words: an accepted record must stay in bounds.
     * ASan catches any read past the exact-size allocation. */
    for (i = 0; i < 200000; ++i)
    {
        UCHAR *Exact;
        ULONG Available, Word, Result;

        Size = Build(Buffer, PS4_3D_OP_DRAW, Draw, 3);
        Seed = Seed * 1103515245U + 12345U;
        Word = sizeof(*Cmd) / 4 + (Seed >> 8) % ((Size - sizeof(*Cmd)) / 4);
        ((ULONG *)Buffer)[Word] = (Seed & 1) ? Seed >> 16 : (Seed >> 16) % 200;
        Seed = Seed * 1103515245U + 12345U;
        if (Seed & 0x10000)
            Cmd->Size = sizeof(*Cmd) + (Seed >> 17) % 8192;
        Available = Cmd->Size < sizeof(*Cmd) ? sizeof(*Cmd) : Cmd->Size;
        Exact = malloc(Available);
        CHECK(Exact != NULL);
        memcpy(Exact, Buffer, Available);
        Result = Ps4WddmRecordSize((const PS4_WDDM_3D_CMD *)Exact, Available);
        CHECK(Result == 0 || Result == Cmd->Size);
        free(Exact);
    }
    return EXIT_SUCCESS;
}
