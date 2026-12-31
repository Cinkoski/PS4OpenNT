/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     The address table of P43D records against the functions that it replaced
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _Inout_
#define _Out_
#define TRUE true
#define FALSE false
#define MAXULONGLONG UINT64_MAX
#define max(a, b) ((a) > (b) ? (a) : (b))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define C_ASSERT(expr) _Static_assert(expr, #expr)
#define UNREFERENCED_PARAMETER(p) ((void)(p))
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

typedef bool BOOLEAN, *PBOOLEAN;
typedef void VOID;
typedef unsigned char UCHAR, *PUCHAR;
typedef uint16_t USHORT;
typedef uint32_t ULONG, UINT, *PULONG;
typedef int32_t LONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef float FLOAT;

#include <ps4/ps4_wddm_3d_ext.h>
#include <ps4/ps4_formats.h>

/*
 * Both sides must ask the same layout helper with the same arguments, so a helper only needs
 * to answer with a hash of them. One question in four fails.
 */
static BOOLEAN Answer(ULONG helper, const void *a, const void *b, const ULONG *values, ULONG count, ULONGLONG *span)
{
    static const UCHAR base; /* For the same result on every run. */
    ULONGLONG hash = 0xcbf29ce484222325ULL ^ helper;
    ULONG i;

    hash = (hash ^ (a ? (uintptr_t)a - (uintptr_t)&base : 0)) * 0x100000001b3ULL;
    hash = (hash ^ (b ? (uintptr_t)b - (uintptr_t)&base : 0)) * 0x100000001b3ULL;
    for (i = 0; i < count; ++i)
        hash = (hash ^ values[i]) * 0x100000001b3ULL;
    hash ^= hash >> 29;
    *span = hash >> 24;
    return (hash & 3) != 0;
}
#define ANSWER(span, a, b, ...) \
    Answer(__LINE__, a, b, (const ULONG[]){0, ##__VA_ARGS__}, \
           sizeof((const ULONG[]){0, ##__VA_ARGS__}) / sizeof(ULONG), span)
#define CMD const PS4_WDDM_3D_CMD *cmd
#define SRV const PS4_3D_SRV_BINDING *srv

static BOOLEAN Ps4Gfx3dMrtColorSpan(ULONG format, ULONG width, ULONG height, ULONG pitch, ULONGLONG *span)
{ return ANSWER(span, NULL, NULL, format, width, height, pitch); }
static BOOLEAN Ps4Gfx3dVolumeBlitSpans(CMD, ULONGLONG *src, ULONGLONG *dst)
{ return ANSWER(src, cmd, NULL) && ANSWER(dst, NULL, cmd); }
static BOOLEAN Ps4Gfx3dBcTiledSrvSpan(CMD, SRV, ULONGLONG *span) { return ANSWER(span, cmd, srv); }
static BOOLEAN Ps4Gfx3dStencilSrvSpan(SRV, ULONGLONG *span) { return ANSWER(span, NULL, srv); }
static BOOLEAN Ps4Gfx3dNativeMip2dSrvSpan(SRV, ULONGLONG *span) { return ANSWER(span, NULL, srv); }
static BOOLEAN Ps4Gfx3dNativeMipsSrvSpan(SRV, ULONGLONG *span) { return ANSWER(span, NULL, srv); }
static BOOLEAN Ps4Gfx3dVolumeSrvSpan(SRV, ULONGLONG *span) { return ANSWER(span, NULL, srv); }
static BOOLEAN Ps4Gfx3dExtSrvSpan(CMD, SRV, ULONGLONG *span) { return ANSWER(span, cmd, srv); }
static ULONG Ps4Gfx3dFormatBytesPerPixel(ULONG format) { return Ps4FormatInfo(format)->Bytes; }
static BOOLEAN Ps4Gfx3dFormatIsBlockCompressed(ULONG format) { return format % 5 == 4; }
static BOOLEAN Ps4WddmIsMsaaSrv(SRV)
{ return Ps4WddmIsMsaaD32S8Srv(srv->Format) || (srv->Flags & (PS4_3D_SRV_MSAA_MASK | PS4_3D_SRV_MSAA_ARRAY)) != 0; }

static BOOLEAN StubMsaaTargetLayout(CMD, ULONG format, ULONG width, ULONG height, ULONG pitch,
                                    PS4_GFX7_MSAA_COLOR_LAYOUT *layout)
{
    ULONGLONG span;
    const BOOLEAN valid = ANSWER(&span, cmd, NULL, format, width, height, pitch);

    layout->AllocationBytes = (ULONG)span;
    return valid;
}
static BOOLEAN StubRgba8TargetLayout(CMD, PS4_GFX7_MSAA_COLOR_LAYOUT *layout)
{ return StubMsaaTargetLayout(cmd, cmd->RtvFormat, cmd->RtvWidth, cmd->RtvHeight, cmd->RtvPitchBytes, layout); }
static BOOLEAN StubDsvMsaaLayout(CMD, PS4_GFX7_MSAA_DEPTH_LAYOUT *layout)
{
    ULONGLONG span;
    const BOOLEAN valid = ANSWER(&span, cmd, NULL);

    layout->AllocationBytes = (ULONG)span;
    return valid;
}
static BOOLEAN StubTransferSpans(CMD, ULONGLONG *src, ULONGLONG *dst)
{ return ANSWER(src, cmd, NULL) && ANSWER(dst, NULL, cmd); }
static BOOLEAN StubCopyRectLayout(CMD, PS4_3D_COPY_RECT *rect)
{ return ANSWER(&rect->SrcEnd, cmd, NULL) && ANSWER(&rect->DstEnd, NULL, cmd); }
static BOOLEAN StubRecordHtile(CMD, ULONGLONG *offset, ULONGLONG *bytes)
{ return ANSWER(offset, cmd, NULL) && ANSWER(bytes, NULL, cmd); }
static BOOLEAN StubDepthSrvSpan(CMD, SRV, ULONG offset, ULONGLONG *span) { return ANSWER(span, cmd, srv, offset); }
static BOOLEAN StubColorSrvSpan(CMD, SRV, ULONG offset, ULONGLONG *span) { return ANSWER(span, cmd, srv, offset); }
static BOOLEAN StubSeparateSrvSpan(SRV, ULONGLONG *span) { return ANSWER(span, NULL, srv); }
static BOOLEAN StubValidPsUav(SRV, ULONGLONG offset, ULONGLONG *span) { return ANSWER(span, NULL, srv, (ULONG)offset); }

#define Ps4Gfx7MsaaTargetLayout StubMsaaTargetLayout
#define Ps4Gfx7Rgba8TargetLayout StubRgba8TargetLayout
#define Ps4Gfx7DsvMsaaLayout StubDsvMsaaLayout
#define Ps4Gfx7MsaaTransferSpans StubTransferSpans
#define Ps4WddmCopyRectLayout StubCopyRectLayout
#define Ps4WddmRecordHtile StubRecordHtile
#define Ps4Gfx7DepthSrvPatchSpan StubDepthSrvSpan
#define Ps4Gfx7ColorSrvPatchSpan StubColorSrvSpan
#define Ps4WddmSeparateSrvSpan StubSeparateSrvSpan
#define Ps4WddmValidPsUav StubValidPsUav

#include "record-table-reference.h"
#include "ps4_wddm_3d_slots.h"

#define EXT_ROWS 3
static ULONG Accepted[RTL_NUMBER_OF(Ps43dSlotRows) + EXT_ROWS], Refused[RTL_NUMBER_OF(Ps43dSlotRows) + EXT_ROWS];
static ULONG MisalignedSo, Records;

static ULONG Random(void)
{
    static ULONGLONG state = 0x9e3779b97f4a7c15ULL;

    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (ULONG)(state >> 16);
}

static ULONG RandomField(void)
{
    static const ULONG values[] = {0, 1, 2, 3, 4, 7, 8, 16, 64, 100, 256, 1024, 4096, 0x10000, 0x80000000, 0xffffffff};
    const ULONG kind = Random() % 4;

    return kind == 0 ? Random() : kind == 1 ? Random() % 128 : kind == 2 ? 1U << Random() % 32 :
           values[Random() % RTL_NUMBER_OF(values)];
}

static void MakeSoTargets(PS4_3D_SO_TARGET *targets, ULONG count)
{
    ULONG i;

    for (i = 0; i < count; ++i)
    {
        targets[i].Enabled = i == 0 || Random() % 2;
        targets[i].BufferBytes = targets[i].Enabled ? 4 + 4 * (Random() % 1000) : 0;
        targets[i].StrideBytes = targets[i].Enabled ? 4 : 0;
        targets[i].OffsetBytes = 0;
    }
}

/* The shapes that Ps4WddmSoPatchSpan asks for, which random fields would hardly ever have. */
static void MakeStreamDraw(PS4_WDDM_3D_CMD *cmd)
{
    ULONG i;

    if (cmd->Op != PS4_3D_OP_DRAW)
        return;
    cmd->Topology = PS4_3D_TOPO_POINTLIST;
    cmd->DrawFlags = 0;
    cmd->InstanceCount = 1;
    cmd->VertexOrIndexCount = 3;
    cmd->Vs.CodeSizeBytes = 256;
    cmd->Vs.PgmRsrc2 = 0x1f20;
    cmd->Ps.CodeSizeBytes = 0;
    if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(cmd))
    {
        cmd->VertexOrIndexCount = cmd->StartVertexOrIndex = cmd->StartInstanceLocation = cmd->BaseVertexLocation = 0;
        cmd->DrawAuto.StrideBytes = cmd->Vbs[0].Stride = 16;
        cmd->DrawAuto.OffsetBytes = 32;
        cmd->DrawAuto.BufferBytes = 1056;
        cmd->Vbs[0].ByteSize = 1024;
        cmd->DrawAuto.Reserved = 0;
        if (PS4_WDDM_3D_CMD_HAS_TESS(cmd))
            Ps4WddmTessMutable(cmd)->Config = Ps4WddmTessConfig(2, 0, 2, 3, 3);
    }
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(cmd) == PS4_WDDM_3D_CMD_VERSION_SO)
    {
        cmd->Vs.PgmRsrc2 = 0x1120;
        cmd->So.BufferBytes = 1024;
        cmd->So.StrideBytes = 16;
        cmd->So.OffsetBytes = 0;
    }
    if (PS4_WDDM_3D_CMD_LAYOUT_VERSION(cmd) == PS4_WDDM_3D_CMD_VERSION_SO_SLOTS)
        MakeSoTargets(cmd->SoSlots, 4);
    if (PS4_WDDM_3D_CMD_HAS_GS_SO(cmd))
    {
        MakeSoTargets(cmd->GsSo.Targets, 4);
        for (i = 0; i < 4; ++i)
            cmd->GsSo.Streams[i] = 0;
        cmd->GsSo.Reserved = 0;
        cmd->GsSo.GeometryPresent = PS4_WDDM_3D_CMD_HAS_TESS(cmd) ? Random() % 2 : 0;
        cmd->GsSo.RasterizedStream = 0xffffffff;
        if (Random() % 2)
        {
            cmd->GsSo.RasterizedStream = 0;
            cmd->Ps.CodeSizeBytes = 512;
        }
        if (PS4_WDDM_3D_CMD_HAS_TESS(cmd))
            Ps4WddmTessMutable(cmd)->Config = Ps4WddmTessConfig(2, 0, 1, 3, 3);
    }
}

static void MakeRing(PS4_WDDM_3D_CMD *cmd)
{
    ULONG esgs, gsvs;

    if (!PS4_WDDM_3D_CMD_HAS_POINT_GS(cmd))
        return;
    cmd->PointGs.EsItemDwords = cmd->PointGs.GsVertexDwords = 8;
    cmd->PointGs.MaxVertices = 3;
    cmd->PointGs.InputVertices = 1;
    CHECK(Ps4WddmGeometryGsRingSizes(1, 8, 8, 3, &esgs, &gsvs, &cmd->PointGs.RingBytes));
}

/* Appends every section that the operation can have. */
static void AddSections(PS4_WDDM_3D_CMD *cmd)
{
    PS4_3D_EXT_HEADER *header = (PS4_3D_EXT_HEADER *)(cmd + 1);
    ULONG stage, i;

    *header = (PS4_3D_EXT_HEADER){PS4_3D_EXT_MAGIC, 0};
    cmd->Size += sizeof(*header);
    for (stage = 0; stage < PS4_3D_EXT_STAGES; ++stage)
    {
        PS4_3D_EXT_SECTION *section = (PS4_3D_EXT_SECTION *)((PUCHAR)cmd + cmd->Size);
        const ULONG count = stage == PS4_3D_EXT_STAGE_SCRATCH ? 1 : 3;

        if ((stage != PS4_3D_EXT_STAGE_SCRATCH && (cmd->Op == PS4_3D_OP_DISPATCH) != (stage == PS4_3D_EXT_STAGE_CS)) ||
            Random() % 4 == 0)
            continue;
        *section = (PS4_3D_EXT_SECTION){stage, PS4_3D_EXT_FIRST_SRV(stage), count, 0};
        for (i = 0; i < count * sizeof(PS4_3D_SRV_BINDING) / sizeof(ULONG); ++i)
            ((ULONG *)(section + 1))[i] = RandomField();
        cmd->Size += sizeof(*section) + count * sizeof(PS4_3D_SRV_BINDING);
        header->SectionCount++;
    }
    if (header->SectionCount == 0)
        cmd->Size = sizeof(*cmd);
}

static void CompareSpans(const PS4_WDDM_3D_CMD *cmd, const PS4_3D_PATCH_SLOT *slot, ULONG offset)
{
    static const ULONG offsets[] = {0, 1, 2, 4, 8, 64, 128, 256, 512, 2048, 0x100004};
    const ULONG row = slot->Row >= Ps43dSlotRows && slot->Row < Ps43dSlotRows + RTL_NUMBER_OF(Ps43dSlotRows) ?
                      (ULONG)(slot->Row - Ps43dSlotRows) : (ULONG)RTL_NUMBER_OF(Ps43dSlotRows) +
                      (slot->Row == &Ps43dExtSrvRow ? 0 : slot->Row == &Ps43dExtScratchRow ? 1 : 2);
    ULONGLONG before, after, src, dst;
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(offsets); ++i)
    {
        const BOOLEAN accepted = OldPatchSpan(cmd, offset, offsets[i], &before);

        /* The old function also checked the surfaces of a resolve or copy with samples when it got
         * the predicate. Ps4RenderP43d has refused such a record before. */
        if (slot->Row->Need == PS4_3D_FACT_RESOURCE_PREDICATE &&
            (cmd->Op == PS4_3D_OP_RESOLVE_RGBA8 || cmd->Op == PS4_3D_OP_COPY_MSAA_RGBA8) &&
            !Ps4Gfx7MsaaTransferSpans(cmd, &src, &dst))
        {
            CHECK(!accepted);
            continue;
        }
        if (Ps4Compute3dPatchSpan(cmd, slot, offsets[i], &after) != accepted || (accepted && before != after))
        {
            fprintf(stderr, "version %#x op %u: address at %u, row %u, allocation offset %u: "
                    "%d %#llx before, %#llx now\n", cmd->Version, cmd->Op, offset, row, offsets[i],
                    accepted, (unsigned long long)before, (unsigned long long)after);
            exit(1);
        }
        ++*(accepted ? &Accepted[row] : &Refused[row]);
        MisalignedSo += accepted && slot->Row->Span == Ps4SoSpan && (offsets[i] & 3) != 0 &&
                        !(slot->Row->Need & PS4_3D_FACT_SO_GS);
    }
}

static void CompareRecord(ULONG version, ULONG op)
{
    static ULONGLONG buffer[1024], first[1024], second[1024];
    PS4_WDDM_3D_CMD *cmd = (PS4_WDDM_3D_CMD *)buffer;
    ULONG i, offset, facts;

    for (i = 0; i < sizeof(*cmd) / sizeof(ULONG); ++i)
        ((ULONG *)cmd)[i] = RandomField();
    cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    cmd->Version = version;
    cmd->Op = op;
    cmd->Size = sizeof(*cmd);
    if (Random() % 4)
        MakeStreamDraw(cmd);
    if (Random() % 4)
        MakeRing(cmd);
    if ((op == PS4_3D_OP_DRAW || op == PS4_3D_OP_DISPATCH) && Random() % 2)
        AddSections(cmd);
    CHECK(cmd->Size <= sizeof(buffer) && Ps4WddmRecordSize(cmd, sizeof(buffer)) == cmd->Size);
    ++Records;

    memcpy(first, buffer, sizeof(buffer));
    memcpy(second, buffer, sizeof(buffer));
    OldZero3dCmdAddresses((PS4_WDDM_3D_CMD *)first);
    Ps4Zero3dCmdAddresses((PS4_WDDM_3D_CMD *)second);
    for (offset = 0; offset < sizeof(buffer); ++offset)
        if (((PUCHAR)first)[offset] != ((PUCHAR)second)[offset])
        {
            fprintf(stderr, "version %#x op %u: byte %u is not cleared as before\n", version, op, offset);
            exit(1);
        }

    facts = Ps4Get3dRecordFacts(cmd);
    for (offset = 0; offset < cmd->Size; offset += 4)
    {
        PS4_3D_PATCH_SLOT slot;
        BOOLEAN write, dsv;
        const BOOLEAN valid = OldIsValid3dPatchSlot(cmd, offset, &write, &dsv);

        if (Ps4Find3dPatchSlot(cmd, facts, offset, &slot) != valid ||
            (valid && (write != ((slot.Row->Flags & PS4_3D_SLOT_WRITE) != 0) ||
                       dsv != ((slot.Row->Flags & PS4_3D_SLOT_DSV) != 0))))
        {
            fprintf(stderr, "version %#x op %u: the address at %u is another slot than before\n", version, op, offset);
            exit(1);
        }
        /* Ps4RenderP43d refuses every other version before it looks at the patches. */
        if (valid && PS4_WDDM_3D_CMD_VALID_VERSION(cmd))
            CompareSpans(cmd, &slot, offset);
    }
}

int main(void)
{
    ULONG layout, op, bit, i;

    for (layout = 0; layout < 32; ++layout)
        for (op = 0; op <= PS4_3D_OP_COPY_MSAA_RGBA8 + 1; ++op)
        {
            /* Each flag alone, any combination of them, and more contents for plain versions. */
            for (bit = 11; bit < 32; ++bit)
                CompareRecord(layout | 1U << bit, op);
            for (i = 0; i < 12; ++i)
                CompareRecord(layout | (Random() & 0xfffff800), op);
            for (i = 0; i < 12; ++i)
                CompareRecord(layout | (Random() & Random() & Random() & 0xfffff800), op);
            for (i = 0; i < 16; ++i)
                CompareRecord(layout, op);
        }

    for (i = 0; i < RTL_NUMBER_OF(Accepted); ++i)
        if (Accepted[i] == 0)
        {
            fprintf(stderr, "no record had a valid patch for row %u\n", i);
            exit(1);
        }
    /* The hole that Ps4SoSpan keeps. */
    CHECK(MisalignedSo != 0);
    printf("PASS: %u records\n", Records);
    return 0;
}
