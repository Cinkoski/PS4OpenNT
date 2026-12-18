/* SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Ahmed ARIF <arif193@gmail.com>
 */
#pragma once
#define DPT_KERNEL
#include <libernt/dwmpresenttracecore.h>
#include <ps4/dxgmms2.h>
extern DPT_BANK g_DxgPresentTrace;
enum DXGK_TRACE_PRODUCER_STAGE
{
    DxgTraceCommandAdmission,
    DxgTraceContextRoom,
    DxgTraceTransactionReacquire,
    DxgTraceDeviceIdle,
    DxgTracePageInTransaction,
    DxgTracePageIn,
    DxgTraceReclaimPlan,
    DxgTraceReclaimSave,
    DxgTracePageInRestore,
    DxgTraceCpuReadSystemSegment,
    DxgTraceCpuReadDeviceSegment,
    DxgTraceCpuReadFlush,
    DxgTraceKmdReadSystemSegment,
    DxgTraceKmdWriteSystemSegment,
    DxgTraceCpuWriteSystemSegment,
    DxgTraceProducerStageCount
};
enum DXGK_TRACE_PIN_STAGE
{
    DxgTracePinAperture,
    DxgTracePinPagingFence,
    DxgTracePinResidencyLock,
    DxgTracePinPageInTransaction,
    DxgTracePinPageIn,
    DxgTracePinPlacement,
    DxgTracePinCacheClean,
    DxgTracePinStageCount
};
typedef struct _DXGK_TRACE_PIN_FAILURE
{
    ULONG Stage, Allocation, Segment, SupportedSegments, TriedSegments;
    ULONG Irql, PageIn, Resident, AccessedPhysically, PendingPlacement;
    ULONG Fence, ReclaimSegment;
    NTSTATUS ReclaimStatus;
    LONG Epoch;
    ULONGLONG Size, Alignment;
    DXGMMS2_VIDMM_PRESSURE_V1 Pressure;
} DXGK_TRACE_PIN_FAILURE;

DPT_SCOPE DxgPresentTraceProducerBegin(PDXGKRNL_CONTEXT Context, ULONG Stage);
VOID DxgPresentTraceProducerEndCopy(DPT_SCOPE Scope, NTSTATUS Status,
                                   ULONGLONG Bytes, ULONGLONG StreamedBytes);
VOID DxgPresentTraceProducerEndCpuUpload(DPT_SCOPE Scope, ULONGLONG Bytes,
                                        ULONGLONG StreamedBytes, BOOLEAN DirectBacking);
FORCEINLINE VOID DxgPresentTraceProducerEndBytes(DPT_SCOPE Scope, NTSTATUS Status, ULONGLONG Bytes)
{
    DxgPresentTraceProducerEndCopy(Scope, Status, Bytes, 0);
}
FORCEINLINE VOID DxgPresentTraceProducerEnd(DPT_SCOPE Scope, NTSTATUS Status)
{
    DxgPresentTraceProducerEndBytes(Scope, Status, 0);
}
VOID DxgPresentTracePinFailure(DPT_SCOPE Scope, const DXGK_TRACE_PIN_FAILURE *Failure,
                              NTSTATUS Status, ULONG Attempts);
#define DXGK_TRACE_PIN_POLICY_UNOBSERVED 0xff
PDXGMMS2_VIDMM_LAYOUT_V1 DxgPresentTraceBeginPinLayout(LONG Epoch, UCHAR **AfterTransient);
VOID DxgPresentTraceEndPinLayout(const DXGMMS2_VIDMM_PRESSURE_V1 *Pressure,
                                ULONG Allocation, ULONG Segment, ULONGLONG Bytes,
                                ULONGLONG Alignment);
DPT_SCOPE DxgPresentTraceContextBegin(ULONG Pid);
VOID DxgPresentTraceContextEnd(DPT_SCOPE Scope, ULONG Node, ULONG Kind);
LONG DxgPresentTraceControl(const DPT_REQUEST *Request, DPT_DOMAIN *Output, ULONG Bytes);
VOID DxgPresentTracePacket(ULONG Pid, ULONG Node, ULONG Fence,
                          DPT_SCOPE Queue, DPT_SCOPE Dispatch, BOOLEAN Complete,
                          ULONGLONG Visit, ULONGLONG Claim, ULONGLONG RootTicks);
