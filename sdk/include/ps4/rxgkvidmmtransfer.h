/*
 * PROJECT:     LiberNT WDDM
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Internal, synchronous VidMm segment transfer interface
 */

#pragma once

#define RXGK_VIDMM_TRANSFER_VERSION 3
#define RXGK_VIDMM_DIRECT_TRANSFER_VERSION 4
static const GUID g_RxgkVidMmTransferGuid =
    {0x7dde5bf0, 0x7367, 0x4369, {0x9e, 0x18, 0x27, 0xc6, 0x95, 0xa4, 0x70, 0x0d}};

typedef SIZE_T (*PRXGK_VIDMM_COPY_FROM_BACKING)(
    _Out_writes_bytes_(Size) PVOID Destination,
    _In_reads_bytes_(Size) const VOID *Source,
    _In_ SIZE_T Size);

/* Both calls require PASSIVE_LEVEL KMD admission and are serialized by VidMm.
 * The caller owns the placement and holds its ledger range in either direction.
 * DmaPending means that the miniport still owns GPU access to the range:
 * the caller must not recycle it until Retire returns TRUE. The miniport
 * must not give the GPU access to the caller's backing pointer. An optional
 * upload copy routine selects the caller's cache-aware CPU copy; do not retain
 * it after Transfer returns. It returns the number of bytes read by streaming. */
typedef NTSTATUS (NTAPI *PRXGK_VIDMM_TRANSFER)(
    _In_ PVOID Context,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _Inout_updates_bytes_(Size) PVOID Backing,
    _In_ SIZE_T Size,
    _In_ BOOLEAN ToSegment,
    _In_opt_ PRXGK_VIDMM_COPY_FROM_BACKING CopyFromBacking,
    _Out_ PBOOLEAN DmaPending);

typedef BOOLEAN (NTAPI *PRXGK_VIDMM_TRANSFER_RETIRE)(_In_ PVOID Context);

typedef struct _RXGK_VIDMM_TRANSFER_INTERFACE
{
    INTERFACE Header;
    PRXGK_VIDMM_TRANSFER Transfer;
    PRXGK_VIDMM_TRANSFER_RETIRE Retire;
} RXGK_VIDMM_TRANSFER_INTERFACE, *PRXGK_VIDMM_TRANSFER_INTERFACE;

/* UploadFromMdl borrows an existing WC MDL from a VidMm-owned backing store;
 * the caller serializes access and owns both operands. Pending quarantines
 * the allocation and its backing until adapter stop. Retire (in either
 * version) must confirm DMA retirement and detach the borrowed mapping
 * before releasing the transfer's ledger hold; it does not publish data.
 * NOT_SUPPORTED is a fallback only when Pending is clear and the destination
 * is untouched. The staging Transfer contract is unchanged in v4. */
typedef NTSTATUS (NTAPI *PRXGK_VIDMM_UPLOAD_FROM_MDL)(
    _In_ PVOID Context,
    _In_ ULONG SegmentId,
    _In_ ULONGLONG SegmentOffset,
    _In_ PMDL Source,
    _In_ SIZE_T Size,
    _Out_ PBOOLEAN Pending);

typedef struct _RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE
{
    RXGK_VIDMM_TRANSFER_INTERFACE Staging;
    PRXGK_VIDMM_UPLOAD_FROM_MDL UploadFromMdl;
} RXGK_VIDMM_DIRECT_TRANSFER_INTERFACE, *PRXGK_VIDMM_DIRECT_TRANSFER_INTERFACE;
