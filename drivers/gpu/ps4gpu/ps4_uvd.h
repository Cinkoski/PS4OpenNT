/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Liverpool Refresh UVD 5.0 bring-up primitives
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"
#include "ps4_video_queue.h"

#define PS4_UVD_LIVERPOOL_VCPU_BYTES 0x2B3000UL
#define PS4_UVD_LIVERPOOL_UCODE_OFFSET 256UL
#define PS4_UVD_LIVERPOOL_UCODE_BYTES 313912UL
#define PS4_UVD_LIVERPOOL_UCODE_VER 0x01005C2BUL
#define PS4_UVD_LIVERPOOL_RING_DWORDS 1024UL
#define PS4_UVD_LIVERPOOL_FETCH_DWORDS 64UL
#define PS4_UVD_LIVERPOOL_H264_FEEDBACK_BYTES 2048UL
#define PS4_UVD_LIVERPOOL_MAX_SESSIONS 16UL

typedef struct _PS4_UVD_VCPU_LAYOUT
{
    ULONG CacheOffsetInQwords[3];
    ULONG CacheSizeBytes[3];
} PS4_UVD_VCPU_LAYOUT;

extern const PS4_UVD_VCPU_LAYOUT Ps4UvdLiverpoolVcpuLayout;

typedef struct _PS4_UVD_BOOT_STATE
{
    ULONG SrbmStatus;
    ULONG SrbmSoftReset;
    BOOLEAN Busy;
    BOOLEAN RequestPending;
    BOOLEAN ResetAsserted;
} PS4_UVD_BOOT_STATE;

NTSTATUS
Ps4UvdReadLiverpoolBootState(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_reads_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Out_ PS4_UVD_BOOT_STATE *State);

typedef struct _PS4_UVD_REGISTER_SNAPSHOT
{
    ULONG SrbmStatus;
    ULONG SrbmSoftReset;
    ULONG Status;
    ULONG VcpuControl;
    ULONG SoftReset;
    ULONG CgcGate;
    ULONG CgcStatus;
    ULONG SuvdCgcGate;
    ULONG SuvdCgcStatus;
    ULONG LmiControl2;
    ULONG LmiStatus;
    ULONG McHubReadControl;
    ULONG McHubWriteControl;
    ULONG RingControl;
    ULONG IbVmid;
    ULONG RingVmid;
    ULONG RingBaseLow;
    ULONG RingBaseHigh;
    ULONG RingReadPointer;
    ULONG RingWritePointer;
    ULONG GbAddressConfig;
    ULONG UdecAddressConfig;
    ULONG UdecDbAddressConfig;
    ULONG UdecDbwAddressConfig;
} PS4_UVD_REGISTER_SNAPSHOT;

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdReadLiverpoolRegisterSnapshot(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_reads_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Out_ PS4_UVD_REGISTER_SNAPSHOT *Snapshot);

typedef enum _PS4_UVD_DMA_STATE
{
    Ps4UvdDmaUnarmed,
    Ps4UvdDmaArmed,
    Ps4UvdDmaDrainRequired,
    Ps4UvdDmaStopUnproven,
    Ps4UvdDmaStopped
} PS4_UVD_DMA_STATE;

struct _PS4_UVD_H264_LIVE_SESSION;
struct _PS4_UVD_H264_WORKSPACE;
struct _PS4_IH_STATE;

typedef struct _PS4_UVD_BOOT_BUFFERS
{
    PPS4_GMC7_STATE Gmc;
    PS4_GPU_ALLOC Vcpu;
    PS4_GPU_ALLOC Ring;
    PS4_UVD_DMA_STATE DmaState;
    ULONGLONG BootEpoch;
    const struct _PS4_UVD_H264_LIVE_SESSION *ActiveSession;
    const struct _PS4_UVD_H264_LIVE_SESSION *OpenSessions[PS4_UVD_LIVERPOOL_MAX_SESSIONS];
    ULONG OpenSessionCount;
    struct _PS4_UVD_H264_WORKSPACE *Workspace;
    BOOLEAN ProbeMcTraffic;
    BOOLEAN ProbeSrbmTraffic;
    BOOLEAN FirmwareLegalConsent;
    PS4_VIDEO_FENCE_QUEUE Queue;
    struct _PS4_IH_STATE *Interrupts;
} PS4_UVD_BOOT_BUFFERS;

typedef struct _PS4_UVD_REGISTER_VALUE
{
    ULONG RegisterDword;
    ULONG Value;
} PS4_UVD_REGISTER_VALUE;

typedef struct _PS4_UVD_BOOT_REGISTER_IMAGE
{
    PS4_UVD_REGISTER_VALUE Entries[19];
} PS4_UVD_BOOT_REGISTER_IMAGE;

/* CPU only; describes static address programming with fetch and writeback disabled. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdBuildLiverpoolBootRegisterImage(
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ ULONG GfxGbAddrConfig,
    _Out_ PS4_UVD_BOOT_REGISTER_IMAGE *Image);

/* Diagnostic primitive. Caller must retain all DMA backing on every path
 * until quiesce is proven, including removal and failed initialization. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdStartLiverpool(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _In_ ULONG GfxGbAddrConfig,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdPrepareLiverpoolBootBuffers(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN VramRing,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdReleaseLiverpoolBootBuffers(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdProbeLiverpoolRing(
    _In_ const PS4_UVD_BOOT_BUFFERS *Buffers);

/* Diagnostic only; caller owns a started UVD instance and serializes submission and teardown. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdRunLiverpoolRingEcho(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers);

/* Diagnostic only: leaves a published echo pending and requires quiesce. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdProbeLiverpoolBlockedRing(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdQuiesceLiverpool(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _Inout_updates_bytes_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Inout_ PS4_UVD_DMA_STATE *DmaState);

/* Caller excludes new submissions and retains all DMA mappings. Optional BAR5 fallback
 * is tried only if BAR4 control reads fail before any control write. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdQuiesceLiverpoolViaIo(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_updates_bytes_opt_(FallbackMmioLength) volatile UCHAR *FallbackMmio,
    _In_ ULONG FallbackMmioLength,
    _Inout_ PS4_UVD_DMA_STATE *DmaState);

NTSTATUS
Ps4UvdReadLiverpoolSrbmViaIo(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Out_ ULONG *SrbmStatus,
    _Out_ ULONG *SrbmReset);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdPrepareLiverpoolVcpu(
    _In_reads_bytes_(FirmwareBytes) const VOID *Firmware,
    _In_ SIZE_T FirmwareBytes,
    _Out_writes_bytes_to_(VcpuBytes, PS4_UVD_LIVERPOOL_VCPU_BYTES) PVOID Vcpu,
    _In_ SIZE_T VcpuBytes);

typedef struct _PS4_UVD_RING_BATCH
{
    ULONG Words[PS4_UVD_LIVERPOOL_FETCH_DWORDS];
} PS4_UVD_RING_BATCH;

typedef enum _PS4_UVD_SESSION_OP
{
    Ps4UvdSessionCreate = 0,
    Ps4UvdSessionDestroy = 2
} PS4_UVD_SESSION_OP;

typedef struct _PS4_UVD_SESSION_COMMAND
{
    ULONG Message[1024];
    ULONG IndirectBuffer[16];
    PS4_UVD_RING_BATCH Batch;
} PS4_UVD_SESSION_COMMAND;

typedef struct _PS4_UVD_H264_LAYOUT
{
    ULONG DpbBytes;
    ULONG PaddedBitstreamBytes;
    ULONG TargetPitch;
    ULONG TargetChromaOffset;
    ULONG TargetBytes;
} PS4_UVD_H264_LAYOUT;

#include <ps4/ps4uvd_h264.h>

typedef struct _PS4_UVD_BUFFER_RANGE
{
    ULONGLONG McAddress;
    SIZE_T Bytes;
} PS4_UVD_BUFFER_RANGE;

typedef struct _PS4_UVD_H264_SESSION
{
    ULONG Handle;
    ULONG CodedWidth, CodedHeight;
    PS4_UVD_BUFFER_RANGE Dpb;
} PS4_UVD_H264_SESSION;

typedef enum _PS4_UVD_H264_SESSION_STATE
{
    Ps4UvdH264SessionClosed,
    Ps4UvdH264SessionOpen,
    Ps4UvdH264SessionUnproven
} PS4_UVD_H264_SESSION_STATE;

typedef struct _PS4_UVD_H264_LIVE_SESSION
{
    PS4_UVD_H264_SESSION Description;
    const PS4_GPU_ALLOC *DpbAllocation;
    PS4_UVD_H264_SESSION OpenDescription;
    const PS4_GPU_ALLOC *OpenDpbAllocation;
    const PS4_UVD_BOOT_BUFFERS *Owner;
    ULONGLONG BootEpoch;
    PS4_UVD_H264_SESSION_STATE State;
    BOOLEAN HasDecodedPicture;
} PS4_UVD_H264_LIVE_SESSION;

typedef struct _PS4_UVD_H264_WORKSPACE
{
    const PS4_UVD_BOOT_BUFFERS *Owner;
    PS4_GPU_ALLOC Dpb, Target, Upload;
    PS4_UVD_H264_LIVE_SESSION Session;
    ULONG MaxSliceBytes;
    ULONG LastFence, LastFeedback;
} PS4_UVD_H264_WORKSPACE;

/* The caller serializes access and keeps the workspace at a stable address.
 * Release it before the boot buffers, and only after confirmed quiesce. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdPrepareLiverpoolH264Workspace(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ ULONG Handle,
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG MaxSliceBytes,
    _Inout_ PS4_UVD_H264_WORKSPACE *Workspace);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdReleaseLiverpoolH264Workspace(
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _Inout_ PS4_UVD_H264_WORKSPACE *Workspace);

/* Normal teardown: release only after confirmed quiesce. Failure leaves the
 * owner's DMA mappings intact; the platform must not proceed to GMC teardown. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdStopAndReleaseLiverpool(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_updates_bytes_opt_(MmioLength) volatile UCHAR *Mmio,
    _In_ ULONG MmioLength,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner);

/* Boot diagnostic, only after independently confirmed local stop. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdProbeLiverpoolSrbmReset(USHORT PciVendorId, USHORT PciDeviceId, ULONG CpuSignature,
                             ULONG_PTR IoBase, ULONG IoLength, PS4_UVD_DMA_STATE DmaState);

/* Boot-only reset of the known NO_FETCH echo batch. Does not prove DMA stop. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdProbeLiverpoolSrbmBlocked(USHORT PciVendorId, ULONG CpuSignature,
                               ULONG_PTR IoBase, ULONG IoLength, const PS4_UVD_BOOT_BUFFERS *Owner);

typedef struct _PS4_UVD_COMMAND_BUFFERS
{
    PS4_UVD_BUFFER_RANGE Message;
    PS4_UVD_BUFFER_RANGE IndirectBuffer;
    PS4_UVD_BUFFER_RANGE Fence;
} PS4_UVD_COMMAND_BUFFERS;

typedef struct _PS4_UVD_H264_BUFFERS
{
    /* The 4 KiB message page is immediately followed by the feedback area. */
    PS4_UVD_COMMAND_BUFFERS Command;
    PS4_UVD_BUFFER_RANGE Bitstream;
    PS4_UVD_BUFFER_RANGE Target;
} PS4_UVD_H264_BUFFERS;

typedef struct _PS4_UVD_H264_DECODE
{
    ULONG Message[1024];
    ULONG Feedback[PS4_UVD_LIVERPOOL_H264_FEEDBACK_BYTES / sizeof(ULONG)];
    ULONG IndirectBuffer[32];
    PS4_UVD_RING_BATCH Batch;
} PS4_UVD_H264_DECODE;

NTSTATUS
Ps4UvdGetLiverpoolH264Layout(
    _In_ ULONG CodedWidth,
    _In_ ULONG CodedHeight,
    _In_ ULONG BitstreamBytes,
    _Out_ PS4_UVD_H264_LAYOUT *Layout);

NTSTATUS
Ps4UvdBuildLiverpoolH264Session(
    _In_ PS4_UVD_SESSION_OP Operation,
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_COMMAND_BUFFERS *Buffers,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_SESSION_COMMAND *Command);

/* CPU only. The caller owns DMA mappings and pads the Annex B bitstream with zeros. */
NTSTATUS
Ps4UvdBuildLiverpoolH264Decode(
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_ const PS4_UVD_H264_BUFFERS *Buffers,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_H264_DECODE *Decode);

#define PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET (2 * PAGE_SIZE)

typedef struct _PS4_UVD_H264_UPLOAD_HEADER
{
    ULONG Message[1024];
    ULONG Feedback[PS4_UVD_LIVERPOOL_H264_FEEDBACK_BYTES / sizeof(ULONG)];
    ULONG IndirectBuffer[32];
    volatile ULONG Fence;
} PS4_UVD_H264_UPLOAD_HEADER;

/* Checks Annex B VCL framing and initial slice header fields, not full H.264 syntax. */
NTSTATUS
Ps4UvdValidateLiverpoolH264Bitstream(
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(Bytes) const UCHAR *Data,
    _In_ ULONG Bytes);

/* Caller owns the idle GTT mapping. Scratch and slice must not alias it or each other.
 * This stages CPU writes only; publication and lifetime management are separate. */
NTSTATUS
Ps4UvdStageLiverpoolH264Decode(
    _In_ const PS4_UVD_H264_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ const PS4_UVD_BUFFER_RANGE *Target,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_H264_DECODE *Scratch);

typedef struct _PS4_UVD_NV12_READBACK
{
    UCHAR *Destination;
    SIZE_T DestinationBytes;
    SIZE_T ChromaOffset;
    ULONG Width, Height, LumaPitch, ChromaPitch;
} PS4_UVD_NV12_READBACK;

#ifdef UNIT_TEST
/* Raw submission entry points for testing transport and binding failures. */
NTSTATUS Ps4UvdProbeResetDuringWrite(const PS4_UVD_BOOT_BUFFERS *Owner, const volatile ULONG *Fence,
                                    const PS4_GPU_ALLOC *Target, const PS4_GPU_ALLOC *Dpb,
                                    const PS4_GPU_ALLOC *Upload);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdSubmitLiverpoolH264Session(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ PS4_UVD_SESSION_OP Operation,
    _Inout_ PS4_UVD_H264_LIVE_SESSION *Session,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ ULONG FenceValue,
    _Out_ PS4_UVD_SESSION_COMMAND *Scratch);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdSubmitLiverpoolH264Decode(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _Inout_ PS4_UVD_H264_LIVE_SESSION *Session,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_ const PS4_GPU_ALLOC *Upload,
    _In_ const PS4_GPU_ALLOC *Target,
    _In_ ULONG FeedbackNumber,
    _In_ ULONG FenceValue,
    _In_opt_ const PS4_UVD_NV12_READBACK *Readback,
    _Out_ PS4_UVD_H264_DECODE *Scratch);
#endif

/* These entry points select the owner's workspace and allocate completion tokens.
 * The caller serializes create, decode, destroy and teardown, and retains DMA
 * mappings after a published failure. Each session starts with an IDR. Decode
 * checks the workspace's payload limit and firmware feedback. Optional
 * readback copies the top-left visible rectangle to non-aliasing kernel memory. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdCommandLiverpoolH264Workspace(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ PS4_UVD_SESSION_OP Operation,
    _Out_ PS4_UVD_SESSION_COMMAND *Scratch);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdDecodeLiverpoolH264Workspace(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ const PS4_UVD_H264_PICTURE *Picture,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _In_opt_ const PS4_UVD_NV12_READBACK *Readback,
    _Out_ PS4_UVD_H264_DECODE *Scratch);

/* Decode into the transport's tightly packed NV12 layout. The caller holds
 * the live workspace and supplies a stable kernel-owned VCL snapshot. */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
Ps4UvdDecodeLiverpoolH264Packed(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Owner,
    _In_ const PS4_UVD_H264_FRAME_TRANSFER *Frame,
    _In_reads_bytes_(SliceBytes) const UCHAR *Slice,
    _In_ ULONG SliceBytes,
    _Out_writes_bytes_(DestinationBytes) UCHAR *Destination,
    _In_ SIZE_T DestinationBytes,
    _Out_ PS4_UVD_H264_DECODE *Scratch);

NTSTATUS
Ps4UvdBuildLiverpoolEcho(
    _In_ ULONG EchoValue,
    _Out_ PS4_UVD_RING_BATCH *Batch);

NTSTATUS
Ps4UvdPrepareLiverpoolAliasEchoPages(_Inout_updates_bytes_(2 * PAGE_SIZE) PVOID Pages);

NTSTATUS
Ps4UvdRunLiverpoolAliasEcho(
    _In_ USHORT PciVendorId,
    _In_ ULONG CpuSignature,
    _Inout_ PS4_UVD_BOOT_BUFFERS *Buffers,
    _In_ ULONGLONG RingAddress,
    _In_ ULONG VmId);

NTSTATUS
Ps4UvdStageLiverpoolBatch(
    _In_ const PS4_UVD_RING_BATCH *Batch,
    _Inout_updates_(RingDwords) ULONG *Ring,
    _In_ ULONG RingDwords,
    _In_ ULONG ReadPointer,
    _In_ ULONG WritePointer,
    _Out_ ULONG *NextWritePointer);
