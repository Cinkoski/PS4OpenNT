/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Host-testable PS4 D3D9 capability and resource policy
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS4D3D9_PAGE_SIZE             4096u
#define PS4D3D9_SURFACE_ALIGNMENT     256u
#define PS4D3D9_MAX_RESOURCE_BYTES    (256u * 1024u * 1024u)
#define PS4D3D9_MAX_TEXTURE_DIMENSION 4096u
#define PS4D3D9_MAX_RENDER_DIMENSION  4096u
#define PS4D3D9_MAX_SUBRESOURCES      32u
#define PS4D3D9_MAX_PATCHES           64u
#define PS4D3D9_MAX_VERTEX_STREAMS    4u

#define PS4D3D9_CREATE_FPU_PRESERVE            0x00000002u
#define PS4D3D9_CREATE_MULTITHREADED           0x00000004u
#define PS4D3D9_CREATE_PUREDEVICE              0x00000010u
#define PS4D3D9_CREATE_SOFTWARE_VERTEX         0x00000020u
#define PS4D3D9_CREATE_HARDWARE_VERTEX         0x00000040u
#define PS4D3D9_CREATE_MIXED_VERTEX            0x00000080u
#define PS4D3D9_CREATE_INVALID_MASK            0x0fff1009u
#define PS4D3D9_CREATE_VERTEX_MASK ( \
    PS4D3D9_CREATE_SOFTWARE_VERTEX | \
    PS4D3D9_CREATE_HARDWARE_VERTEX | \
    PS4D3D9_CREATE_MIXED_VERTEX)
#define PS4D3D9_PRESENT_LOCKABLE_BACKBUFFER       0x00000001u
#define PS4D3D9_PRESENT_DISCARD_DEPTHSTENCIL      0x00000002u
#define PS4D3D9_PRESENT_DEVICECLIP                0x00000004u
#define PS4D3D9_PRESENT_VIDEO                     0x00000010u
#define PS4D3D9_PRESENT_NOAUTOROTATE              0x00000020u
#define PS4D3D9_PRESENT_UNPRUNED_MODE             0x00000040u
#define PS4D3D9_PRESENT_KNOWN_FLAGS               0x00000ff7u
#define PS4D3D9_PRESENT_INTERVAL_DEFAULT          0x00000000u
#define PS4D3D9_PRESENT_INTERVAL_ONE              0x00000001u
#define PS4D3D9_PRESENT_INTERVAL_IMMEDIATE        0x80000000u

/* A slot holds the vertex and pixel shader constants of one draw. A 64 KiB
 * command buffer takes 14 draws, so one buffer serves a whole batch. */
#define PS4D3D9_CONSTANT_PIXEL_OFFSET 4096u
#define PS4D3D9_CONSTANT_SLOT_BYTES   4608u
#define PS4D3D9_CONSTANT_SLOTS        16u
#define PS4D3D9_CONSTANT_BUFFERS      8u

typedef struct _PS4D3D9_CONSTANT_RING
{
    uint32_t Buffer;        /* buffer and slot of the last upload */
    uint32_t Slot;
    int Uploaded;           /* Buffer and Slot are valid */
    int Open;               /* the last upload belongs to the queued batch */
    uint8_t Queued[PS4D3D9_CONSTANT_BUFFERS]; /* used by the queued batch */
} PS4D3D9_CONSTANT_RING;

typedef struct _PS4D3D9_RESOURCE_LAYOUT
{
    uint32_t BytesPerPixel;
    uint32_t RowPitch;
    uint32_t SlicePitch;
    uint32_t StorageBytes;
    uint32_t SubresourceBytes;
} PS4D3D9_RESOURCE_LAYOUT;

static inline int
Ps4D3d9DeviceIdSupported(uint32_t VendorId, uint32_t DeviceId)
{
    return VendorId == 0x1002u &&
           (DeviceId == 0x9923u || DeviceId == 0x9924u);
}

static inline int
Ps4D3d9CreateFlagsValid(uint32_t Flags)
{
    uint32_t Vertex = Flags & PS4D3D9_CREATE_VERTEX_MASK;

    if ((Flags & PS4D3D9_CREATE_INVALID_MASK) != 0)
        return 0;
    if (Vertex != PS4D3D9_CREATE_SOFTWARE_VERTEX &&
        Vertex != PS4D3D9_CREATE_HARDWARE_VERTEX &&
        Vertex != PS4D3D9_CREATE_MIXED_VERTEX)
        return 0;
    return (Flags & PS4D3D9_CREATE_PUREDEVICE) == 0 ||
           Vertex == PS4D3D9_CREATE_HARDWARE_VERTEX;
}

static inline int
Ps4D3d9PresentParametersValid(
    uint32_t Flags,
    int Windowed,
    int AutoDepthStencil,
    uint32_t PresentationInterval,
    uint32_t FullScreenRefresh)
{
    if ((Flags & ~PS4D3D9_PRESENT_KNOWN_FLAGS) != 0)
        return 0;
    if ((Flags & PS4D3D9_PRESENT_DISCARD_DEPTHSTENCIL) != 0 &&
        !AutoDepthStencil)
        return 0;
    if (Windowed)
    {
        if ((Flags & PS4D3D9_PRESENT_NOAUTOROTATE) != 0 ||
            FullScreenRefresh != 0 ||
            (PresentationInterval != PS4D3D9_PRESENT_INTERVAL_DEFAULT &&
             PresentationInterval != PS4D3D9_PRESENT_INTERVAL_ONE &&
             PresentationInterval != PS4D3D9_PRESENT_INTERVAL_IMMEDIATE))
            return 0;
    }
    return 1;
}

static inline int
Ps4D3d9AlignUp(uint32_t Value, uint32_t Alignment, uint32_t *Out)
{
    uint32_t Add;

    if (Out == NULL || Alignment == 0 ||
        (Alignment & (Alignment - 1u)) != 0)
        return 0;
    Add = Alignment - 1u;
    if (Value > UINT32_MAX - Add)
        return 0;
    *Out = (Value + Add) & ~Add;
    return 1;
}

static inline int
Ps4D3d9RangeValid(
    uint32_t Offset,
    uint32_t Count,
    uint32_t Stride,
    uint32_t ByteSize)
{
    uint64_t Range;

    if (Stride == 0 || Offset > ByteSize)
        return 0;
    Range = (uint64_t)Count * Stride;
    return Range <= ByteSize - Offset;
}

/*
 * Choose the slot for new constants. A submitted batch keeps its buffers to
 * itself, so that a write never waits for the batch before it. Returns zero if
 * the queued batch uses the whole ring and must be submitted first.
 */
static inline int
Ps4D3d9ConstantRingNext(
    const PS4D3D9_CONSTANT_RING *Ring,
    uint32_t *Buffer,
    uint32_t *Slot)
{
    if (Ring->Open && Ring->Slot + 1u < PS4D3D9_CONSTANT_SLOTS)
    {
        *Buffer = Ring->Buffer;
        *Slot = Ring->Slot + 1u;
        return 1;
    }
    *Buffer = (Ring->Buffer + 1u) % PS4D3D9_CONSTANT_BUFFERS;
    *Slot = 0;
    return !Ring->Queued[*Buffer];
}

/* The constants are in the slot that Ps4D3d9ConstantRingNext chose. */
static inline void
Ps4D3d9ConstantRingUploaded(
    PS4D3D9_CONSTANT_RING *Ring,
    uint32_t Buffer,
    uint32_t Slot)
{
    Ring->Buffer = Buffer;
    Ring->Slot = Slot;
    Ring->Uploaded = 1;
    Ring->Open = 1;
}

/* The queued commands left the command buffer. */
static inline void
Ps4D3d9ConstantRingSubmitted(PS4D3D9_CONSTANT_RING *Ring)
{
    uint32_t Index;

    Ring->Open = 0;
    for (Index = 0; Index < PS4D3D9_CONSTANT_BUFFERS; ++Index)
        Ring->Queued[Index] = 0;
}

static inline int
Ps4D3d9DepthStencilBytes(
    uint32_t Pitch,
    uint32_t Height,
    int HasStencil,
    uint32_t *Out)
{
    uint64_t HeightAligned;
    uint64_t DepthBytes;
    uint64_t DepthAligned;
    uint64_t StencilBytes = 0;
    uint64_t Total;

    if (Out == NULL || Pitch == 0 || Height == 0)
        return 0;
    HeightAligned = ((uint64_t)Height + 7u) & ~7ULL;
    DepthBytes = (uint64_t)Pitch * HeightAligned;
    DepthAligned = (DepthBytes + 255u) & ~255ULL;
    if (HasStencil)
    {
        StencilBytes =
            (((uint64_t)Pitch + 3u) / 4u) * HeightAligned;
        if (DepthAligned > UINT32_MAX ||
            StencilBytes > UINT32_MAX - DepthAligned)
            return 0;
    }
    else if (DepthAligned > UINT32_MAX)
    {
        return 0;
    }
    Total = DepthAligned + StencilBytes;
    if (Total == 0 || Total > UINT32_MAX)
        return 0;
    *Out = (uint32_t)Total;
    return 1;
}

static inline int
Ps4D3d9PlanResource(
    uint32_t Width,
    uint32_t Height,
    uint32_t Depth,
    uint32_t BytesPerPixel,
    uint32_t Mips,
    int BlockCompressed,
    int RenderTarget,
    PS4D3D9_RESOURCE_LAYOUT *Out)
{
    uint32_t MaxDimension = RenderTarget ?
        PS4D3D9_MAX_RENDER_DIMENSION : PS4D3D9_MAX_TEXTURE_DIMENSION;
    uint32_t Total = 0, Mip;
    uint64_t Pitch, Slice;
    uint32_t BlockWidth, BlockHeight, BlockBytes, Alignment;

    if (Out == NULL || Width == 0 || Height == 0 || Depth == 0 ||
        Mips == 0 || Mips > PS4D3D9_MAX_SUBRESOURCES ||
        Width > MaxDimension || Height > MaxDimension ||
        Depth > MaxDimension || BytesPerPixel == 0)
        return 0;

    BlockWidth = BlockCompressed ? 4u : 1u;
    BlockHeight = BlockCompressed ? 4u : 1u;
    BlockBytes = BytesPerPixel;
    Alignment = RenderTarget ? PS4D3D9_SURFACE_ALIGNMENT :
                              PS4D3D9_PAGE_SIZE;

    for (Mip = 0; Mip < Mips; ++Mip)
    {
        uint32_t BlocksX = (Width + BlockWidth - 1u) / BlockWidth;
        uint32_t BlocksY = (Height + BlockHeight - 1u) / BlockHeight;
        uint32_t AlignedPitch;
        uint64_t Level;

        Pitch = (uint64_t)BlocksX * BlockBytes;
        if (Pitch == 0 || Pitch > UINT32_MAX)
            return 0;
        if (!Ps4D3d9AlignUp((uint32_t)Pitch, Alignment, &AlignedPitch))
            return 0;
        Slice = (uint64_t)AlignedPitch * BlocksY;
        Level = Slice * Depth;
        if (Level > UINT32_MAX || Level > UINT32_MAX - Total)
            return 0;
        Total += (uint32_t)Level;
        if (Total > PS4D3D9_MAX_RESOURCE_BYTES)
            return 0;

        if (Width > 1u)
            Width >>= 1;
        if (Height > 1u)
            Height >>= 1;
        if (Depth > 1u)
            Depth >>= 1;
        if (Mip == 0)
        {
            Out->RowPitch = AlignedPitch;
            Out->SlicePitch = Slice <= UINT32_MAX ? (uint32_t)Slice : 0;
            Out->SubresourceBytes =
                Level <= UINT32_MAX ? (uint32_t)Level : 0;
        }
    }

    if (!Ps4D3d9AlignUp(Total, PS4D3D9_PAGE_SIZE, &Total))
        return 0;
    Out->BytesPerPixel = BytesPerPixel;
    Out->StorageBytes = Total;
    return Total <= PS4D3D9_MAX_RESOURCE_BYTES;
}

#ifdef __cplusplus
}
#endif
