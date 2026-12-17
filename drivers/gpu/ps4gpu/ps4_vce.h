/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Liverpool/Gladius VCE H.264 engine
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include "ps4_gmc7.h"
#include "ps4_video_queue.h"
#include <ps4/ps4vce_h264.h>

#define PS4_VCE_LIVERPOOL_VCPU_BYTES       0x0D0000UL
#define PS4_VCE_GLADIUS_VCPU_BYTES         0x0E5000UL
#define PS4_VCE_RING_DWORDS                1024UL
#define PS4_VCE_RING_BYTES                 (PS4_VCE_RING_DWORDS * sizeof(ULONG))
#define PS4_VCE_RING_BATCH_DWORDS          16UL
#define PS4_VCE_IB_DWORDS                  2048UL
#define PS4_VCE_IB_BYTES                   (PS4_VCE_IB_DWORDS * sizeof(ULONG))
#define PS4_VCE_FEEDBACK_BYTES             4096UL
#define PS4_VCE_UPLOAD_BYTES               (PS4_VCE_IB_BYTES + sizeof(ULONG))
#define PS4_VCE_LIVERPOOL_POOL_BYTES       0x006A4000UL
#define PS4_VCE_GLADIUS_POOL_BYTES         0x00400000UL
#define PS4_VCE_MAX_SESSIONS               PS4_VCE_H264_MAX_SESSIONS

struct _PS4_IH_STATE;
struct _PS4_VCE_H264_WORKSPACE;

typedef enum _PS4_VCE_REVISION
{
    Ps4VceRevisionUnsupported,
    Ps4VceRevisionLiverpool,
    Ps4VceRevisionGladius
} PS4_VCE_REVISION;

typedef enum _PS4_VCE_DMA_STATE
{
    Ps4VceDmaUnarmed,
    Ps4VceDmaArmed,
    Ps4VceDmaDrainRequired,
    Ps4VceDmaStopUnproven,
    Ps4VceDmaStopped
} PS4_VCE_DMA_STATE;

typedef struct _PS4_VCE_BOOT_BUFFERS
{
    PPS4_GMC7_STATE Gmc;
    PS4_GPU_ALLOC Vcpu;
    PS4_GPU_ALLOC Ring;
    PS4_VCE_REVISION Revision;
    PS4_VCE_DMA_STATE DmaState;
    ULONGLONG BootEpoch;
    BOOLEAN FirmwareLegalConsent;
    BOOLEAN HardwareQualified;
    PS4_VIDEO_FENCE_QUEUE Queue;
    struct _PS4_IH_STATE *Interrupts;
    struct _PS4_VCE_H264_WORKSPACE *Workspace;
    const struct _PS4_VCE_H264_WORKSPACE *OpenSessions[PS4_VCE_MAX_SESSIONS];
    ULONG OpenSessionCount;
    ULONG FirmwareCodeBytes;
    ULONG_PTR IoBase;
    ULONG IoLength;
} PS4_VCE_BOOT_BUFFERS;

typedef struct _PS4_VCE_RANGE
{
    ULONGLONG McAddress;
    SIZE_T Bytes;
} PS4_VCE_RANGE;

typedef struct _PS4_VCE_WORKSPACE_LAYOUT
{
    ULONG Pitch;
    ULONG InputRows;
    ULONG InputBytes;
    ULONG MetadataOffset;
    ULONG BitstreamOffset;
    ULONG HeaderOffset;
    ULONG FeedbackOffset;
    ULONG DirectBitstreamOffset;
    ULONG PoolBytes;
    ULONG PrivateBytes;
    ULONG RecordBytes;
} PS4_VCE_WORKSPACE_LAYOUT;

typedef enum _PS4_VCE_SESSION_STATE
{
    Ps4VceSessionClosed,
    Ps4VceSessionOpen,
    Ps4VceSessionUnproven
} PS4_VCE_SESSION_STATE;

static inline PS4_VCE_SESSION_STATE
Ps4VceSessionAfterSubmissionFailure(
    _In_ PS4_VCE_SESSION_STATE State,
    _In_ PS4_VCE_DMA_STATE DmaState)
{
    return DmaState == Ps4VceDmaArmed ? State : Ps4VceSessionUnproven;
}

static inline BOOLEAN
Ps4VceWorkspaceMayRelease(
    _In_ PS4_VCE_SESSION_STATE State,
    _In_ PS4_VCE_DMA_STATE DmaState)
{
    return DmaState == Ps4VceDmaStopped ||
           (DmaState == Ps4VceDmaArmed && State == Ps4VceSessionClosed);
}

typedef struct _PS4_VCE_H264_WORKSPACE
{
    const PS4_VCE_BOOT_BUFFERS *Owner;
    ULONG Handle;
    PS4_VCE_H264_CONFIG Config;
    PS4_VCE_WORKSPACE_LAYOUT Layout;
    PS4_GPU_ALLOC Private;
    PS4_GPU_ALLOC Input;
    PS4_GPU_ALLOC Upload;
    PS4_VCE_SESSION_STATE State;
    ULONG NativeHandle;
    ULONG Record;
    ULONG LastFence;
    BOOLEAN Started;
    BOOLEAN HasEncodedPicture;
} PS4_VCE_H264_WORKSPACE;

typedef struct _PS4_VCE_COMMAND_IMAGE
{
    ULONG Words[PS4_VCE_IB_DWORDS];
    ULONG Dwords;
} PS4_VCE_COMMAND_IMAGE;

typedef struct _PS4_VCE_RING_BATCH
{
    ULONG Words[PS4_VCE_RING_BATCH_DWORDS];
} PS4_VCE_RING_BATCH;

typedef struct _PS4_VCE_UPLOAD_HEADER
{
    ULONG IndirectBuffer[PS4_VCE_IB_DWORDS];
    volatile ULONG Fence;
} PS4_VCE_UPLOAD_HEADER;

NTSTATUS
Ps4VceRevisionForDevice(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Out_ PS4_VCE_REVISION *Revision);

NTSTATUS
Ps4VceGetWorkspaceLayout(
    _In_ PS4_VCE_REVISION Revision,
    _In_ const PS4_VCE_H264_CONFIG *Config,
    _Out_ PS4_VCE_WORKSPACE_LAYOUT *Layout);

NTSTATUS
Ps4VcePrepareBootBuffers(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PPS4_GMC7_STATE Gmc,
    _In_ BOOLEAN LegalConsentGranted,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers);

NTSTATUS
Ps4VceStart(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers);

NTSTATUS
Ps4VceStop(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _In_ ULONG CpuSignature,
    _In_ ULONG_PTR IoBase,
    _In_ ULONG IoLength,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers);

NTSTATUS
Ps4VcePrepareH264Workspace(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _In_ ULONG Handle,
    _In_ const PS4_VCE_H264_CONFIG *Config,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace);

NTSTATUS
Ps4VceReleaseH264Workspace(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace);

NTSTATUS
Ps4VceReleaseBootBuffers(
    _Inout_ PS4_VCE_BOOT_BUFFERS *Buffers);

NTSTATUS
Ps4VceCreateH264Session(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch);

NTSTATUS
Ps4VceEncodeH264Packed(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_reads_bytes_(InputBytes) const UCHAR *Input,
    _In_ ULONG InputBytes,
    _Out_writes_bytes_to_(OutputBytes, *EncodedBytes) UCHAR *Output,
    _In_ ULONG OutputBytes,
    _Out_ ULONG *EncodedBytes,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch);

NTSTATUS
Ps4VceDestroyH264Session(
    _In_ USHORT PciVendorId,
    _In_ USHORT PciDeviceId,
    _Inout_ PS4_VCE_BOOT_BUFFERS *Owner,
    _Inout_ PS4_VCE_H264_WORKSPACE *Workspace,
    _Out_ PS4_VCE_COMMAND_IMAGE *Scratch);

NTSTATUS
Ps4VceBuildLiverpoolCreate(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ ULONG SessionHandle,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image);

NTSTATUS
Ps4VceBuildGladiusCreate(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ ULONG SessionHandle,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image);

NTSTATUS
Ps4VceBuildLiverpoolEncode(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_ ULONGLONG InputGpuAddress,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image);

NTSTATUS
Ps4VceBuildGladiusEncode(
    _In_ const PS4_VCE_H264_WORKSPACE *Workspace,
    _In_ const PS4_VCE_H264_PICTURE *Picture,
    _In_ ULONGLONG InputGpuAddress,
    _In_ BOOLEAN Initial,
    _In_ BOOLEAN RateChanged,
    _Out_ PS4_VCE_COMMAND_IMAGE *Image);
