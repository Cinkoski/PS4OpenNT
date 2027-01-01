/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     PS4 WDDM DMA queue and completion fixture
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ps4/ps4gpu_model.h>
#include "ps4_vs_so_dxbc_probe.h"

#define _In_
#define _In_opt_
#define _In_reads_(n)
#define _In_reads_opt_(n)
#define _Out_writes_(n)
#define _Out_writes_bytes_(n)
#define _Inout_updates_(n)
#define _Inout_updates_bytes_(n)
#define _Inout_
#define _Inout_opt_
#define _Out_
#define _Out_opt_
#define TRUE true
#define FALSE false
#define STATUS_SUCCESS 0
#define STATUS_NOT_SUPPORTED (-1)
#define STATUS_DEVICE_BUSY (-2)
#define STATUS_INSUFFICIENT_RESOURCES (-3)
#define STATUS_IO_TIMEOUT (-4)
#define STATUS_INVALID_PARAMETER (-5)
#define STATUS_BUFFER_TOO_SMALL (-6)
#define STATUS_INVALID_ADDRESS (-7)
#define STATUS_DEVICE_NOT_READY (-8)
#define STATUS_DATA_ERROR (-9)
#define STATUS_INVALID_DEVICE_STATE (-10)
#define STATUS_INVALID_BUFFER_SIZE (-11)
#define STATUS_DEVICE_HARDWARE_ERROR (-12)
#define STATUS_DEVICE_CONFIGURATION_ERROR (-13)
#define STATUS_UNSUCCESSFUL (-14)
#define STATUS_DEVICE_PROTOCOL_ERROR (-15)
#define SOFTGPU_SEGMENT_ID 1
#define SOFTGPU_CMD_FLAG_TO_SLAB 1
#define FORCEINLINE static inline
#define CONST const
#define NT_SUCCESS(status) ((status) >= 0)
#define PS4_WDDM_PENDING_RING_SIZE 4u
#define PS4_WDDM_PUMP_MS 1u
#define PS4_WDDM_DPC_MAX_RETIRES 2u
#define PS4_WDDM_DPC_MAX_STEPS 32u
#define WATCHDOG_MS 16u
#define PS4_GFX3D_RING_SLOTS 4u
#define PS4_GFX3D_IB_SLOT_BYTES (12288u + 256u)
#define PS4_GFX3D_FENCE_TIMEOUT_MS 250u
#define PS4_GFX3D_MAX_DIM 8192u
#define CIK_SPI_SHADER_32_R 1u
#define CIK_SPI_SHADER_FP16_ABGR 4u
#define CIK_SPI_SHADER_UINT16_ABGR 7u
#define CIK_SPI_SHADER_SINT16_ABGR 8u
#define CIK_SPI_SHADER_32_ABGR 9u
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define FIELD_OFFSET(type, member) offsetof(type, member)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlFillMemory(p, n, v) memset(p, v, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
#define RtlMoveMemory(d, s, n) memmove(d, s, n)
#define RtlCompareMemory(a, b, n) (memcmp(a, b, n) ? 0 : (n))
#define KeMemoryBarrier() ((void)0)
#define MAXULONG UINT32_MAX
#define MAXUSHORT UINT16_MAX
#define MAXULONG_PTR UINTPTR_MAX
#define MAXULONGLONG UINT64_MAX
#define PAGE_SIZE 4096ULL
#define PS4GPU_ENABLE_VIDMM_VRAM 1
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define ASSERT(expr) CHECK(expr)
#define C_ASSERT(expr) _Static_assert(expr, #expr)
#define PAGED_CODE() ((void)0)
#define PASSIVE_LEVEL 0
#define DPRINT1 IgnoreGpuLog
#define NTAPI
#define SOFTGPU_NODE_3D 0
#define PS4GPU_SRV_NATIVE_MIP2D (1UL << 6)
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

typedef bool BOOLEAN, *PBOOLEAN;
typedef char CHAR;
typedef void VOID;
typedef void *PVOID;
typedef unsigned char UCHAR, *PUCHAR;
typedef uint32_t ULONG, *PULONG;
typedef uint32_t UINT;
typedef int32_t LONG;
typedef int64_t LONG64;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef size_t SIZE_T, *PSIZE_T;
typedef uintptr_t ULONG_PTR;
typedef float FLOAT;
typedef int KIRQL, NTSTATUS;
typedef struct { LONG64 QuadPart; } LARGE_INTEGER;
typedef LARGE_INTEGER PHYSICAL_ADDRESS;
typedef struct { PVOID Bytes; ULONG Size; BOOLEAN CpuMapped; } TEST_MDL, *PMDL;
#define MmGetMdlByteOffset(mdl) 0U
#define MmGetMdlByteCount(mdl) ((mdl)->Size)
#define HandleToUlong(handle) ((ULONG)(uintptr_t)(handle))
#define PsGetCurrentProcessId() NULL
typedef struct { LARGE_INTEGER BaseAddress, NumberOfBytes; } PHYSICAL_MEMORY_RANGE;
static LONG InterlockedCompareExchange(volatile LONG *Value, LONG Exchange, LONG Comparand)
{
    const LONG Previous = *Value;
    if (Previous == Comparand)
        *Value = Exchange;
    return Previous;
}

static LONG64 InterlockedCompareExchange64(volatile LONG64 *Value, LONG64 Exchange, LONG64 Comparand)
{
    (void)Exchange;
    (void)Comparand;
    return __atomic_load_n(Value, __ATOMIC_ACQUIRE);
}
#include <ps4/ps4_wddm_3d_ext.h>
#include <ps4/ps4_formats.h>
#include <ps4/ps4gfx7_mip.h>
#include <ps4/ps4gfx7_bc.h>
#include "ps4_vram_reservation.h"
#include "ps4_vs_srv_probe_shaders.h"

typedef struct
{
    PULONG Base;
    ULONG Pos, MaxDwords;
    BOOLEAN Overflow;
} PS4_IB_BUILDER, *PPS4_IB_BUILDER;

typedef enum { Ps4WddmEngineNone, Ps4WddmEngineSdma, Ps4WddmEngineGfx } PS4_WDDM_ENGINE;
typedef enum
{
    Ps4WddmSlotFree, Ps4WddmSlotHwInFlight, Ps4WddmSlotQueuedHw, Ps4WddmSlotQueuedSoftGpu
} PS4_WDDM_SLOT_STATE;
typedef struct
{
    PS4_WDDM_SLOT_STATE State;
    PS4_WDDM_ENGINE Engine;
    ULONG WddmFenceId;
    ULONGLONG HwFence, DmaPhys, DmaGpuVa;
    const UCHAR *DmaVa;
    BOOLEAN VirtualAddressing;
    ULONG StartOffset, NextOffset, EndOffset;
    BOOLEAN NullRendering;
    PVOID VirtualDmaCopy;
    SIZE_T VirtualDmaCopySize;
} PS4_WDDM_PENDING_SLOT, *PPS4_WDDM_PENDING_SLOT;
typedef struct
{
    BOOLEAN Initialized, ComputeQueuePublished, ResetQuarantined;
    volatile LONG EngineResets;
    ULONGLONG Done, VidMmDone;
    struct { ULONGLONG NextFence, CompletedFence; } GfxRing;
    struct { ULONGLONG NextFence, CompletedFence; } Engine[2];
    struct { BOOLEAN Ready; } ComputeRing;
    struct { ULONG TileModeArray[32], MacroTileModeArray[16], NumShaderEngines; } Config;
} HW_RING, *PPS4_GFX7_STATE, *PPS4_SDMA_STATE;
typedef struct
{
    ULONGLONG Address;
    ULONG Allocations, Frees;
    ULONG PciDeviceId;
    NTSTATUS Failure;
    BOOLEAN Initialized;
    BOOLEAN GartReady, GartMdlInvalidationFailed;
    int AllocLock;
    PS4_VRAM_RESERVATION WddmVramReserve;
} PS4_GMC7_STATE, *PPS4_GMC7_STATE;

typedef struct
{
    ULONGLONG Size, GpuMcAddr;
    void *CpuVa;
} PS4_GPU_ALLOC, *PPS4_GPU_ALLOC;

static void Ps4Gmc7VramFree(PPS4_GMC7_STATE gmc, PS4_GPU_ALLOC *allocation);

typedef struct
{
    HW_RING *Gfx;
    ULONG NextSlot;
    ULONGLONG SlotFence[PS4_GFX3D_RING_SLOTS];
    BOOLEAN SlotIsCompute[PS4_GFX3D_RING_SLOTS];
    BOOLEAN Initialized;
    int Lock;
    int WddmNeedsClearState;
    int BaseStateInitialized;
    PPS4_GMC7_STATE Gmc;
    struct { PUCHAR CpuVa; ULONGLONG GpuMcAddr; } IbBo;
    struct { ULONGLONG GpuMcAddr; } ShaderBo;
    PS4_GPU_ALLOC PointGsProbeBo, GeometryGsProbeBo, GsSoProbeBo, TessProbeBo, TessGsProbeBo;
    BOOLEAN AdvancedProbePending;
    BOOLEAN GeometryGsProbePassed, PointGsProbePassed, TessProbePassed, TessGsProbePassed;
    BOOLEAN CompiledVsSoProbePassed, MultiSlotSoProbePassed, GsSoProbePassed, SoStatsProbePassed;
    BOOLEAN MsaaSrgbProbePassed;
    BOOLEAN MsaaIntegerProbePassed;
    BOOLEAN MsaaFormatsProbePassed;
    BOOLEAN MsaaOpaqueFormatsProbePassed;
    BOOLEAN MsaaDepthSrvProbePassed;
    BOOLEAN MsaaD16SrvProbePassed;
    BOOLEAN MsaaD32S8SrvsProbePassed;
    BOOLEAN ExperimentalMsaaArrayEnabled;
    BOOLEAN MsaaTargetsEnabled;
    BOOLEAN MsaaResolveProbePassed;
    BOOLEAN ShaderScratchEnabled;
} PS4_GFX3D_STATE, *PPS4_GFX3D_STATE;
typedef struct
{
    ULONGLONG Address;
    ULONG Format, Width, Height, PitchBytes, ColorWriteMask, BlendEnable;
} PS4GPU_MRT_TARGET;
#define PS4GPU_MRT_MAX_TARGETS PS4_3D_MAX_RTVS
typedef struct
{
    ULONG ExportMask;
    PS4GPU_MRT_TARGET Rtvs[PS4GPU_MRT_MAX_TARGETS - 1];
} PS4_WDDM_3D_MRT, *PPS4_WDDM_3D_MRT;
typedef struct
{
    ULONGLONG Rtv, Src, Dst, Predicate;
    ULONGLONG VsCode, PsCode, GsCode, GsCopyVsCode, PointGsRing;
    ULONGLONG TessHsCode, TessDsCode, TessRing;
    ULONGLONG Scratch;
    ULONGLONG Vbs[PS4_3D_MAX_VBS];
    const struct _PS4_GFX7_TESS_TRI_BACKING *ProbeTessTri;
    const struct _PS4_GFX7_ADVANCED_PROBE *ProbeAdvanced;
    ULONGLONG PsSrvs[PS4_3D_MAX_PS_SRVS];
    ULONGLONG VsSrvs[PS4_3D_MAX_VS_SRVS];
    ULONGLONG VsCbs[PS4_3D_MAX_VS_CBS], PsCbs[PS4_3D_MAX_PS_CBS];
    BOOLEAN ProbeSeparateVsSrvs, ProbeGeometryGs, ProbeTess, ProbeSoStats;
    ULONGLONG Indirect;
    ULONG MsaaSrvMask;
    ULONGLONG CsUavs[PS4_3D_MAX_CS_UAVS], CsCounters[PS4_3D_MAX_CS_UAVS];
    ULONGLONG SoBuffers[4], SoCursors[4];
    const PS4_WDDM_3D_MRT *Mrt;
} PS4_WDDM_3D_ADDRS, *PPS4_WDDM_3D_ADDRS;
static NTSTATUS TestBuildTessRaster(const PS4_WDDM_3D_CMD *, const PS4_WDDM_3D_ADDRS *,
                                   void *, ULONGLONG, ULONG, PULONGLONG, PULONG);
static NTSTATUS TestBuildAdvancedRaster(const PS4_WDDM_3D_CMD *, const PS4_WDDM_3D_ADDRS *,
                                       void *, ULONGLONG, ULONG, PULONGLONG, PULONG);
static NTSTATUS TestSubmitAdvancedRaster(ULONGLONG, ULONG, PULONGLONG);
static NTSTATUS TestBuildGeometryGs(const PS4_WDDM_3D_CMD *, const PS4_WDDM_3D_ADDRS *,
                                   void *, ULONGLONG, ULONG, PULONGLONG, PULONG);
static NTSTATUS TestSubmitGeometryGs(ULONGLONG, ULONG, PULONGLONG);
static NTSTATUS TestBuildGsSo(const PS4_WDDM_3D_CMD *, const PS4_WDDM_3D_ADDRS *,
                             void *, ULONGLONG, ULONG, PULONGLONG, PULONG);
static NTSTATUS TestSubmitGsSo(PULONGLONG);
/* The stream-output probe shares the submission path of the geometry GS probe. */
static BOOLEAN GsSoProbe;
static UINT GsSoStats; /* 1: exact counts, 2: swapped counts, 3: a sample without its valid bit. */
static ULONG GeometryGsDwords; /* Nonzero while the geometry GS probe runs. */
typedef struct
{
    ULONGLONG Count, Bytes, StreamedBytes, Lock100ns, Copy100ns, Fence100ns, Total100ns;
} PS4_WDDM_VIDMM_RAM_TIMING, *PPS4_WDDM_VIDMM_RAM_TIMING;
typedef SIZE_T (*PRXGK_VIDMM_COPY_FROM_BACKING)(PVOID, const VOID *, SIZE_T);
typedef enum
{
    Ps4SdmaVidMmNoProbe, Ps4SdmaVidMmBeforeFetch, Ps4SdmaVidMmAfterPrefix
} PS4_SDMA_VIDMM_PROBE;
/* WDDM times */
typedef struct
{
    PS4_WDDM_TIMES Times;
    BOOLEAN Initialized, Enabled, Resetting, RestartReady, Preempting, TimerInitialized, TimerArmed, FaultReported, SwBusy,
            ClockRaised;
    ULONG PreemptionFenceId;
    BOOLEAN SwHandoffActive, Gfx3dReady, BounceAllocated;
    HW_RING *Gfx, *Sdma;
    PPS4_GMC7_STATE Gmc;
    struct _SOFTGPU_DEVICE *Device;
    int VidMmTransferLock;
    PVOID VidMmTransferBacking;
    PMDL VidMmDirectProbeMdl;
    PS4_GPU_ALLOC VidMmDirectSource;
    SIZE_T VidMmTransferSize;
    ULONGLONG VidMmTransferMc, VidMmTransferUnretiredFence;
    ULONG VidMmTransferCompletedDirections;
    BOOLEAN VidMmTransferQualified, VidMmRamTransferEnabled, VidMmTransferCancelled;
    BOOLEAN VidMmRamDownloadOnly;
    ULONG VidMmDirectUploadLimit;
    BOOLEAN VidMmDirectMapUncertain;
    BOOLEAN VidMmLateFenceProbeArmed, VidMmLateFenceProbePending;
    PS4_SDMA_VIDMM_PROBE VidMmPendingFenceProbeArmed, VidMmPendingFenceProbeSubmitted;
    ULONGLONG VidMmPendingFenceProbeVramOffset;
    PS4_WDDM_VIDMM_RAM_TIMING VidMmRamTiming[2];
    ULONGLONG SlabPhysBase;
    SIZE_T SlabSize;
    PPS4_GFX3D_STATE Gfx3d;
    PS4_GPU_ALLOC GfxIbPool, BounceVram, SlabGart;
    BOOLEAN SlabMapUncertain;
    ULONG GfxIbSlotCount, SwHandoffFence;
    ULONGLONG GfxIbSlotFence[2];
    PPS4_WDDM_PENDING_SLOT PendingRing;
    ULONG PendingHead, PendingTail, FaultedFence;
    NTSTATUS FaultStatus;
    ULONGLONG TimerDeadline100ns;
    LONG64 QueuedHwPumps, DeferredSoftGpu, VirtualSubmits, TdrResets, PreemptionRequests, PreemptionsCompleted;
    LONG64 HwSubmits, HwBlts, HwOverlapBlts;
    LONG64 HwFills, HwLinearFills, HwNops, HwGfx3dSubmits, HwGfx3dDraws, HwGfx3dClears;
    LONG64 HwGfx3dBlts, Hw3dSdmaCopies, WatchdogTicks, DmaFaults;
    int Lock, PendingNotifyDpc, WatchdogTimer;
    BOOLEAN GfxEngineWait;
    ULONGLONG LastSdmaFence, LastGfxFence, WaitingSdmaFence, WaitingGfxFence;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;
typedef struct
{
    ULONG CompletedFence, CurrentFence;
} SOFTGPU_ENGINE, *PSOFTGPU_ENGINE;
typedef struct
{
    ULONG NodeOrdinal, EngineOrdinal, PreemptionFenceId;
} DXGKARG_PREEMPTCOMMAND;
typedef struct
{
    ULONG NodeOrdinal, EngineOrdinal, LastAbortedFenceId;
} DXGKARG_RESETENGINE;
#define DXGK_INTERRUPT_DMA_PREEMPTED 2
typedef struct
{
    int InterruptType;
    struct
    {
        ULONG PreemptionFenceId;
        ULONG LastCompletedFenceId;
        ULONG NodeOrdinal, EngineOrdinal;
    } DmaPreempted;
} DXGKARGCB_NOTIFY_INTERRUPT_DATA;
typedef struct
{
    struct _SOFTGPU_DEVICE *Device;
    ULONG PreemptionFenceId, LastCompletedFenceId;
} PS4_WDDM_PREEMPT_NOTIFY_CTX, *PPS4_WDDM_PREEMPT_NOTIFY_CTX;
typedef struct _SOFTGPU_DEVICE
{
    BOOLEAN Stopped, Resetting;
    void *PlatformContext;
    PUCHAR FrameBuffer, LocalMemory;
    LARGE_INTEGER FrameBufferPhys, LocalMemoryPhysical;
    SIZE_T FrameBufferSize, LocalMemorySize, DmaWorkspaceSize;
    int FenceLock;
    SOFTGPU_ENGINE Engines[1];
    struct
    {
        void *DeviceHandle;
        void (*DxgkCbQueueDpc)(void *);
        void (*DxgkCbNotifyDpc)(void *);
        void (*DxgkCbNotifyInterrupt)(void *, const DXGKARGCB_NOTIFY_INTERRUPT_DATA *);
        NTSTATUS (*DxgkCbSynchronizeExecution)(void *, BOOLEAN (NTAPI *)(void *),
                                                void *, ULONG, PBOOLEAN);
    } DxgkInterface;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct
{
    ULONGLONG SlabAddress, SystemAddress, ByteCount;
    ULONG Flags, Color;
} SOFTGPU_CMD;
typedef struct { BOOLEAN Initialized, Enabled, Vsync; } IH_STATE;
typedef struct
{
    struct { IH_STATE Ih; } Hw;
    PS4_WDDM_DMA_STATE WddmDma;
} PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;
typedef struct { ULONG Fence; NTSTATUS Status; } NOTICE;
static unsigned VirtualCopyReleases;
static void MmFreeContiguousMemory(void *Memory)
{
    CHECK(Memory != NULL);
    VirtualCopyReleases++;
}
typedef struct { ULONG PreemptionFence, LastCompletedFence; } PREEMPT_NOTICE;

static struct
{
    PS4_WDDM_PENDING_SLOT Slots[PS4_WDDM_PENDING_RING_SIZE];
    BOOLEAN Flags[PS4_WDDM_PENDING_RING_SIZE];
} Pending;
static HW_RING Gfx, Sdma;
static PS4GPU_CONTEXT Context;
static PS4_WDDM_DMA_STATE *const FixtureDma = &Context.WddmDma;
static SOFTGPU_DEVICE Device;
static unsigned LockDepth, Queues, Drains, NoticeCount, HandOffs, Attempts, Emits;
static unsigned FenceReads;
static unsigned RetryMs;
static unsigned VsyncPulses, RetireKicks;
static unsigned PreemptNoticeCount;
static BOOLEAN NotifySucceeds;
static NTSTATUS EmitStatus;
static NTSTATUS DrainGfxStatus, DrainSdmaStatus, StopMecStatus;
static BOOLEAN GartFailureDuringMecStop;
static NTSTATUS GfxResetEngineStatus;
static unsigned StopMecAttempts;
static unsigned GfxResetEngineAttempts;
static ULONGLONG DrainTime;
static unsigned ResourceReleases;
static PPS4_WDDM_DMA_STATE TransferProbe;
static BOOLEAN FixtureTransferOutstanding;
static NOTICE Notices[8];
static PREEMPT_NOTICE PreemptNotices[8];

static void KeAcquireSpinLock(int *lock, KIRQL *old_irql)
{
    if (TransferProbe && lock == &TransferProbe->Lock &&
        (TransferProbe != FixtureDma || TransferProbe->VidMmTransferLock))
    {
        CHECK(!LockDepth && TransferProbe->VidMmTransferLock == 1);
        *old_irql = (KIRQL)LockDepth++;
        return;
    }
    CHECK((!LockDepth && lock == &Device.FenceLock) || (LockDepth <= 1 && lock == &FixtureDma->Lock));
    *old_irql = (KIRQL)LockDepth++;
}

static void KeReleaseSpinLock(int *lock, KIRQL old_irql)
{
    if (TransferProbe && lock == &TransferProbe->Lock &&
        (TransferProbe != FixtureDma || TransferProbe->VidMmTransferLock))
    {
        CHECK(LockDepth == 1 && TransferProbe->VidMmTransferLock == 1 && !old_irql);
        --LockDepth;
        return;
    }
    CHECK((LockDepth == 1 && lock == &Device.FenceLock) || (LockDepth <= 2 && lock == &FixtureDma->Lock));
    CHECK(--LockDepth == (unsigned)old_irql);
}

static ULONGLONG Ps4SdmaQueryCompletedFence(HW_RING *ring)
{
    CHECK(LockDepth == 2 && ring == &Sdma);
    FenceReads++;
    return ring->Done;
}

static ULONGLONG Ps4Gfx7QueryCompletedFence(HW_RING *ring, BOOLEAN compute)
{
    CHECK((LockDepth == 2 || LockDepth == 0) && ring == &Gfx && !compute);
    FenceReads++;
    return ring->Done;
}

static LONG64 QpcTicks;
static LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *frequency)
{
    if (frequency)
        frequency->QuadPart = 2000000; /* Two ticks are a microsecond. */
    return (LARGE_INTEGER){.QuadPart = QpcTicks};
}

static PPS4_GFX3D_STATE SrvProbe;
static ULONG SrvProbeDraws, SrvProbeCorruptAt, SrvProbeTimeOutAt;
static PS4_WDDM_3D_ADDRS SrvProbeAddrs;
static PS4_3D_OCCLUSION_RESULT *AdvancedZpass;
static ULONG AdvancedSamples;
static NTSTATUS AdvancedSubmitStatus;

static NTSTATUS Ps4Gfx7WaitFence(HW_RING *ring, BOOLEAN compute, ULONGLONG fence, ULONG timeout)
{
    if (SrvProbe != NULL)
    {
        CHECK(ring == SrvProbe->Gfx && !compute && fence == SrvProbeDraws && timeout == PS4_GFX3D_FENCE_TIMEOUT_MS);
        return SrvProbeDraws == SrvProbeTimeOutAt ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
    }
    CHECK(ring == &Gfx && compute && fence == 17 && timeout == PS4_GFX3D_FENCE_TIMEOUT_MS);
    return ring->Done >= fence ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

BOOLEAN Ps4Gfx3dMrtColorSpan(ULONG format, ULONG width, ULONG height, ULONG pitch, PULONGLONG span);

static BOOLEAN Ps4WddmTranslateOptAddr(const PS4_WDDM_DMA_STATE *wddm,
        ULONGLONG addr, ULONGLONG span, PULONGLONG out)
{
    CHECK(wddm == FixtureDma);
    if (addr == 0) /* Unused slots are valid. */
    {
        *out = 0;
        return TRUE;
    }
    if (addr >= 0x40000000 && addr <= 0x41000000) /* Room for tessellation rings. */
    {
        *out = addr + 0x40000000;
        return span <= 0x41000000 - addr;
    }
    if (addr >= 0x100000000 && addr <= 0x110000000) /* Room for planes with samples. */
    {
        *out = addr + 0x40000000;
        return span <= 0x110000000 - addr;
    }
    if (addr < 0x10000 || addr > 0x14000 || span > 0x14000 - addr)
        return FALSE;
    *out = 0x20000 + addr - 0x10000;
    return TRUE;
}

enum { Executive, KernelMode };
static ULONGLONG TransferFence;
static ULONGLONG TransferCorruptFence;
static PMDL DirectSource;
static BOOLEAN DirectWaitLeavesBusy;
static const ULONGLONG DirectSourceMc = 0xf50000000ULL;
static BOOLEAN DirectGartOwned, DirectMapFailureRetains, DirectCorruptRemap, DirectCorruptFlush;
static unsigned DirectUnmapAttempts, DirectCpuMaps, DirectSourceFlushes;
static NTSTATUS DirectMapStatus, DirectSubmitStatus, DirectUnmapStatus;

enum { MmWriteCombined, NormalPagePriority, MM_ALLOCATE_FULLY_REQUIRED = 1, MM_DONT_ZERO_ALLOCATION = 2 };
#define MdlMappingNoWrite 0x80000000UL
#define PS4_GMC7_DMA_MAX_ADDR 0xffffffffffULL
#define ExFreePool free

static PMDL MmAllocatePagesForMdlEx(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip,
                                    ULONG bytes, int cache, ULONG flags)
{
    CHECK(!DirectSource && low.QuadPart == PAGE_SIZE && high.QuadPart == PS4_GMC7_DMA_MAX_ADDR &&
          skip.QuadPart == 0 && TransferProbe && bytes + PAGE_SIZE == TransferProbe->VidMmTransferSize &&
          cache == MmWriteCombined &&
          (flags & MM_ALLOCATE_FULLY_REQUIRED));
    DirectSource = calloc(1, sizeof(*DirectSource));
    CHECK(DirectSource != NULL);
    DirectSource->Bytes = malloc(bytes);
    CHECK(DirectSource->Bytes != NULL);
    DirectSource->Size = bytes;
    return DirectSource;
}

static PVOID MmMapLockedPagesSpecifyCache(PMDL mdl, int mode, int cache, PVOID address, BOOLEAN bugcheck, int priority)
{
    CHECK(mdl == DirectSource && mode == KernelMode && cache == MmWriteCombined &&
          !mdl->CpuMapped && !address && !bugcheck &&
          (ULONG)priority == (NormalPagePriority | (DirectCpuMaps != 0 ? MdlMappingNoWrite : 0)));
    if (++DirectCpuMaps == 2 && DirectCorruptRemap)
        ((PUCHAR)mdl->Bytes)[PAGE_SIZE] ^= 1;
    mdl->CpuMapped = TRUE;
    return mdl->Bytes;
}

static VOID MmUnmapLockedPages(PVOID address, PMDL mdl)
{
    CHECK(mdl == DirectSource && address == mdl->Bytes && mdl->CpuMapped);
    mdl->CpuMapped = FALSE;
}

static VOID MmFreePagesFromMdl(PMDL mdl)
{
    CHECK(mdl == DirectSource && !mdl->CpuMapped && !DirectGartOwned);
    free(mdl->Bytes);
    DirectSource = NULL;
}

static VOID KeInvalidateRangeAllCaches(PVOID address, ULONG size)
{
    if (DirectSource && address == DirectSource->Bytes)
    {
        CHECK(DirectSource->CpuMapped && size == DirectSource->Size);
        if (++DirectSourceFlushes == 2 && DirectCorruptFlush)
            ((PUCHAR)DirectSource->Bytes)[PAGE_SIZE] ^= 1;
        return;
    }
    CHECK(TransferProbe && size <= TransferProbe->VidMmTransferSize);
    ULONG_PTR start = (ULONG_PTR)TransferProbe->VidMmTransferBacking;
    CHECK((ULONG_PTR)address >= start &&
          (ULONG_PTR)address - start <= TransferProbe->VidMmTransferSize - size);
}

static NTSTATUS Ps4Gmc7GartMapExternalMdl(PPS4_GMC7_STATE gmc, PMDL mdl, ULONG offset, ULONG size,
                                         BOOLEAN writable, PPS4_GPU_ALLOC mapping, PULONGLONG address, PBOOLEAN retain)
{
    CHECK(gmc == TransferProbe->Gmc && mdl == DirectSource && mdl->CpuMapped && !offset && size == mdl->Size &&
          !writable && !DirectGartOwned);
    *retain = DirectMapStatus != STATUS_SUCCESS && DirectMapFailureRetains;
    DirectGartOwned = *retain || DirectMapStatus == STATUS_SUCCESS;
    *address = DirectMapStatus == STATUS_SUCCESS ? DirectSourceMc : 0;
    *mapping = *address ? (PS4_GPU_ALLOC){.GpuMcAddr = *address, .Size = size} : (PS4_GPU_ALLOC){0};
    return DirectMapStatus;
}

static NTSTATUS TestDetachWddmSlab(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC mapping);

static NTSTATUS Ps4Gmc7GartUnmapExternal(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC mapping)
{
    if (mapping == &FixtureDma->SlabGart)
        return TestDetachWddmSlab(gmc, mapping);
    CHECK(gmc == TransferProbe->Gmc && DirectGartOwned && mapping->GpuMcAddr == DirectSourceMc);
    CHECK(TransferFence == 0 || TransferProbe->Sdma->VidMmDone >= TransferFence ||
          (TransferProbe->VidMmTransferCancelled && TransferProbe->RestartReady));
    ++DirectUnmapAttempts;
    if (DirectUnmapStatus == STATUS_SUCCESS)
    {
        DirectGartOwned = FALSE;
        *mapping = (PS4_GPU_ALLOC){0};
    }
    return DirectUnmapStatus;
}

static void KeWaitForSingleObject(int *lock, int reason, int mode, BOOLEAN alert, void *timeout)
{
    CHECK(((SrvProbe && lock == &SrvProbe->Lock) ||
           lock == &FixtureDma->VidMmTransferLock ||
           (TransferProbe && (lock == &TransferProbe->VidMmTransferLock ||
                              lock == &TransferProbe->Gmc->AllocLock))) &&
          *lock == 0 && reason == Executive &&
          mode == KernelMode && !alert && timeout == NULL);
    if (lock == &FixtureDma->VidMmTransferLock)
    {
        CHECK(!LockDepth);
        if (FixtureTransferOutstanding)
        {
            CHECK(FixtureDma->Resetting || !FixtureDma->Enabled);
            /* A transfer admitted before gate closure publishes a lost fence
             * before releasing its mutex. */
            FixtureTransferOutstanding = FALSE;
            FixtureDma->VidMmTransferUnretiredFence = 7;
            DrainSdmaStatus = STATUS_DEVICE_BUSY;
        }
    }
    *lock = 1;
}

static void KeReleaseMutex(int *lock, BOOLEAN wait)
{
    CHECK(((SrvProbe && lock == &SrvProbe->Lock) ||
           lock == &FixtureDma->VidMmTransferLock ||
           (TransferProbe && (lock == &TransferProbe->VidMmTransferLock ||
                              lock == &TransferProbe->Gmc->AllocLock))) && *lock == 1 && !wait);
    *lock = 0;
}

static void Ps4Gmc7FlushHdp(void *gmc)
{
    if (TransferProbe && gmc == TransferProbe->Gmc)
    {
        return;
    }
    if (gmc != NULL && gmc == FixtureDma->Gmc)
    {
        CHECK(!LockDepth && FixtureDma->RestartReady);
        return;
    }
    CHECK(SrvProbe && gmc == SrvProbe->Gmc && SrvProbe->Lock == 1);
}

static PUCHAR ResolveVidMmTransferAddress(ULONGLONG mc, ULONG bytes)
{
    const SOFTGPU_DEVICE *device = TransferProbe->Device;
    if (DirectGartOwned && mc >= DirectSourceMc && bytes <= DirectSource->Size &&
        mc - DirectSourceMc <= DirectSource->Size - bytes)
    {
        return (PUCHAR)DirectSource->Bytes + (mc - DirectSourceMc);
    }
    const struct {
        ULONGLONG Mc;
        PUCHAR Base;
        SIZE_T Size;
    } ranges[] = {
        {TransferProbe->VidMmTransferMc, TransferProbe->VidMmTransferBacking, TransferProbe->VidMmTransferSize},
        {TransferProbe->Gmc->WddmVramReserve.GpuMcAddr, device->LocalMemory, device->LocalMemorySize},
        {TransferProbe->SlabGart.GpuMcAddr, device->FrameBuffer, TransferProbe->SlabSize}
    };

    for (unsigned i = 0; i < RTL_NUMBER_OF(ranges); ++i)
        if (ranges[i].Base && mc >= ranges[i].Mc && bytes <= ranges[i].Size &&
            mc - ranges[i].Mc <= ranges[i].Size - bytes)
            return ranges[i].Base + (mc - ranges[i].Mc);
    CHECK(FALSE);
    return NULL;
}

static ULONGLONG TransferLastDst, TransferLastSrc;

static NTSTATUS Ps4SdmaCopyLinearOnEngine(HW_RING *sdma, ULONG instance,
                                         ULONGLONG dst, ULONGLONG src, ULONG bytes, PS4_SDMA_VIDMM_PROBE probe,
                                         PULONGLONG fence)
{
    CHECK(TransferProbe && sdma == TransferProbe->Sdma && instance == 1);
    CHECK(TransferProbe->VidMmTransferLock == 1 && TransferProbe->Gmc->AllocLock == 1);
    CHECK(dst < src ? bytes <= src - dst : bytes <= dst - src);
    if (src == DirectSourceMc)
    {
        CHECK((dst == TransferProbe->VidMmTransferMc ||
               (dst >= TransferProbe->SlabGart.GpuMcAddr &&
                dst - TransferProbe->SlabGart.GpuMcAddr < TransferProbe->SlabSize)) &&
              probe == Ps4SdmaVidMmNoProbe);
        if (DirectSubmitStatus != STATUS_SUCCESS)
            return DirectSubmitStatus;
    }
    PUCHAR output = ResolveVidMmTransferAddress(dst, bytes);
    const void *input = ResolveVidMmTransferAddress(src, bytes);
    TransferLastDst = dst;
    TransferLastSrc = src;
    *fence = ++TransferFence;
    if (probe != Ps4SdmaVidMmNoProbe)
    {
        CHECK(bytes == 3 * 1024 * 1024 && dst >= TransferProbe->VidMmTransferMc &&
              sdma->VidMmDone == *fence - 1);
        for (ULONG i = 0; i < bytes; ++i)
            CHECK(output[i] == 0xa5);
        if (probe == Ps4SdmaVidMmAfterPrefix)
        {
            memcpy(output, input, PAGE_SIZE);
            sdma->VidMmDone = *fence;
            ++*fence;
            ++TransferFence;
        }
        return STATUS_SUCCESS;
    }
    memcpy(output, input, bytes);
    if (*fence == TransferCorruptFence)
        output[bytes - 1] ^= 1;
    return STATUS_SUCCESS;
}

static NTSTATUS Ps4SdmaWaitFenceOnEngine(HW_RING *sdma, ULONG instance, ULONGLONG fence, ULONG timeout)
{
    (void)timeout;
    CHECK(TransferProbe && sdma == TransferProbe->Sdma && instance == 1 && fence == TransferFence);
    CHECK(TransferProbe->VidMmTransferLock == 1 && TransferProbe->Gmc->AllocLock == 0);
    if (DirectWaitLeavesBusy)
        DrainSdmaStatus = STATUS_DEVICE_BUSY;
    return sdma->VidMmDone >= fence ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

static NTSTATUS Ps4Gfx3dBuildWddmCmdIb(PPS4_GFX3D_STATE state, const PS4_WDDM_3D_CMD *cmd,
    const PS4_WDDM_3D_ADDRS *addrs, BOOLEAN d3d, void *cpu, ULONGLONG mc, ULONG bytes,
    PULONGLONG ib, PULONG dwords)
{
    ULONGLONG span;
    if (addrs->ProbeTessTri)
    {
        CHECK(state == SrvProbe && d3d);
        return TestBuildTessRaster(cmd, addrs, cpu, mc, bytes, ib, dwords);
    }
    if (addrs->ProbeAdvanced)
    {
        CHECK(state == SrvProbe && d3d);
        return TestBuildAdvancedRaster(cmd, addrs, cpu, mc, bytes, ib, dwords);
    }
    if (addrs->ProbeGeometryGs || GsSoProbe)
    {
        CHECK(state == SrvProbe && d3d);
        return (GsSoProbe ? TestBuildGsSo : TestBuildGeometryGs)(cmd, addrs, cpu, mc, bytes, ib, dwords);
    }
    CHECK(state == SrvProbe && cpu == SrvProbe->IbBo.CpuVa && mc == SrvProbe->IbBo.GpuMcAddr &&
          bytes == PS4_GFX3D_IB_SLOT_BYTES && d3d && addrs->ProbeSeparateVsSrvs &&
          PS4_WDDM_3D_CMD_HAS_VS_SRVS(cmd) && cmd->RtvWidth == 8 && cmd->RtvHeight == 8 && cmd->RtvPitchBytes == 256);
    CHECK(Ps4WddmSeparateSrvSpan(&cmd->VsSrvs[PS4_SRV_PROBE_VS_SLOT], &span));
    CHECK(addrs->Rtv == mc + PS4_GFX3D_IB_SLOT_BYTES && addrs->Rtv < addrs->VsCode && addrs->VsCode < addrs->PsCode);
    for (UINT i = 0; i < 8UL; ++i)
    {
        CHECK(Ps4WddmSeparateSrvSpan(&cmd->PsSrvs[i], &span) && span == 256);
        CHECK(addrs->PsSrvs[i] != addrs->VsSrvs[PS4_SRV_PROBE_VS_SLOT]);
        for (UINT j = 0; j < i; ++j)
            CHECK(addrs->PsSrvs[i] != addrs->PsSrvs[j]);
    }
    SrvProbeAddrs = *addrs;
    *ib = mc + 0x600;
    *dwords = 1;
    return STATUS_SUCCESS;
}

static ULONG *SrvProbeCpu(ULONGLONG mc)
{
    CHECK(mc >= SrvProbe->IbBo.GpuMcAddr && mc - SrvProbe->IbBo.GpuMcAddr < 2 * PS4_GFX3D_IB_SLOT_BYTES);
    return (ULONG *)(SrvProbe->IbBo.CpuVa + (mc - SrvProbe->IbBo.GpuMcAddr));
}

static NTSTATUS Ps4Gfx7SubmitIb(HW_RING *ring, BOOLEAN compute, ULONGLONG ib, ULONG dwords, ULONG flags, PULONGLONG fence)
{
    if (GeometryGsDwords)
    {
        CHECK(ring == SrvProbe->Gfx && !compute && !flags);
        return GsSoProbe ? TestSubmitGsSo(fence) : TestSubmitGeometryGs(ib, dwords, fence);
    }
    if (AdvancedZpass)
    {
        CHECK(ring == SrvProbe->Gfx && !compute && !flags);
        return TestSubmitAdvancedRaster(ib, dwords, fence);
    }
    if (SrvProbe && SrvProbe->Gfx->Config.NumShaderEngines == 2)
    {
        CHECK(ring == SrvProbe->Gfx && !compute && !flags &&
              ib == SrvProbe->IbBo.GpuMcAddr && dwords == SrvProbe->NextSlot);
        *fence = ++SrvProbeDraws;
        return STATUS_SUCCESS;
    }
    ULONG vs = *SrvProbeCpu(SrvProbeAddrs.VsSrvs[PS4_SRV_PROBE_VS_SLOT]) & 0xff;
    ULONG red = vs;
    ULONG *rtv = SrvProbeCpu(SrvProbeAddrs.Rtv);
    CHECK(ring == SrvProbe->Gfx && !compute && !flags && ib == SrvProbe->IbBo.GpuMcAddr + 0x600 && dwords == 1);
    for (UINT i = 0; i < 8UL; ++i)
        red &= *SrvProbeCpu(SrvProbeAddrs.PsSrvs[i]) & 0xff;
    *fence = ++SrvProbeDraws;
    for (UINT y = 0; y < 8; ++y)
        for (UINT x = 0; x < 8; ++x)
            rtv[y * 64 + x] = 0xff000000 | (vs << 8) | red;
    if (SrvProbeDraws == SrvProbeCorruptAt)
        rtv[7 * 64 + 7] = 0;
    return STATUS_SUCCESS;
}

static BOOLEAN Ps4WddmNotifyFenceLocked(PSOFTGPU_DEVICE device, ULONG fence, NTSTATUS status)
{
    CHECK(LockDepth == 2 && device == &Device);
    Attempts++;
    if (!NotifySucceeds)
        return FALSE;
    if (NT_SUCCESS(status) &&
        (device->Engines[0].CompletedFence == 0 ||
         (LONG)(fence - device->Engines[0].CompletedFence) > 0))
        device->Engines[0].CompletedFence = fence;
    CHECK(NoticeCount < sizeof(Notices) / sizeof(*Notices));
    Notices[NoticeCount++] = (NOTICE){fence, status};
    return TRUE;
}

static BOOLEAN Ps4WddmNotifyRetireLocked(PSOFTGPU_DEVICE device, ULONG fence)
{
    return Ps4WddmNotifyFenceLocked(device, fence, STATUS_SUCCESS);
}

static void Ps4WddmFailLocked(PPS4_WDDM_DMA_STATE wddm, ULONG fence, NTSTATUS status)
{
    CHECK(LockDepth == 2 && wddm == FixtureDma && !wddm->FaultedFence && !NT_SUCCESS(status));
    wddm->FaultedFence = fence;
    wddm->FaultStatus = status;
}

static BOOLEAN Ps4WddmSoftGpuEngineBusyLocked(PPS4_WDDM_DMA_STATE wddm, PSOFTGPU_DEVICE device)
{
    CHECK(LockDepth == 2 && wddm == FixtureDma && device == &Device);
    return wddm->SwBusy;
}

static BOOLEAN Ps4WddmEnqueueToSoftGpuLocked(PPS4_WDDM_DMA_STATE wddm, PSOFTGPU_DEVICE device,
        const PS4_WDDM_PENDING_SLOT *slot)
{
    CHECK(!Ps4WddmSoftGpuEngineBusyLocked(wddm, device));
    CHECK(slot == &Pending.Slots[wddm->PendingHead % PS4_WDDM_PENDING_RING_SIZE]);
    wddm->SwBusy = TRUE;
    HandOffs++;
    return TRUE;
}

/* One letter per emission: S or G is a chunk of eight bytes on that ring, - has no packets,
 * B is a busy ring and X a bad record. NULL selects the fixed emission of the older cases. */
static const char *EmitScript;
static ULONG EmitStarts[80];
static ULONGLONG EmitFences[3];

static NTSTATUS Ps4WddmTryEmitHwDma(PPS4_WDDM_DMA_STATE wddm, ULONGLONG phys, const UCHAR *va,
        ULONG start, ULONG end, BOOLEAN null_rendering, PS4_WDDM_ENGINE active,
        PS4_WDDM_ENGINE *engine, PULONGLONG fence, PULONG next, PBOOLEAN is_ps43d)
{
    CHECK(LockDepth == 2 && wddm == FixtureDma && phys == 1 && va == (const UCHAR *)&Pending && !null_rendering);
    if (EmitScript)
    {
        const char step = *EmitScript++;

        CHECK(step && start < end && Emits < RTL_NUMBER_OF(EmitStarts));
        EmitStarts[Emits++] = start;
        *is_ps43d = TRUE;
        if (step == 'B' || step == 'X')
            return step == 'B' ? STATUS_DEVICE_BUSY : STATUS_NOT_SUPPORTED;
        *engine = step == 'S' ? Ps4WddmEngineSdma : step == 'G' ? Ps4WddmEngineGfx : Ps4WddmEngineNone;
        *fence = step == '-' ? 0 : ++EmitFences[*engine];
        *next = start + 8;
        return STATUS_SUCCESS;
    }
    CHECK(active == Ps4WddmEngineNone && start == 8 && end == 16);
    Emits++;
    *is_ps43d = TRUE;
    if (!NT_SUCCESS(EmitStatus))
        return EmitStatus;
    *engine = Ps4WddmEngineSdma;
    *fence = 6;
    *next = end;
    return STATUS_SUCCESS;
}

static ULONG Ps4WddmInFlightPollDelayMs(const PS4_WDDM_DMA_STATE *wddm, PS4_WDDM_ENGINE engine)
{
    CHECK(LockDepth == 2 && wddm == FixtureDma);
    return engine == Ps4WddmEngineGfx ? WATCHDOG_MS : PS4_WDDM_PUMP_MS;
}

static void Ps4WddmArmTimerLocked(PPS4_WDDM_DMA_STATE wddm, ULONG delay)
{
    CHECK(LockDepth == 2 && wddm == FixtureDma);
    wddm->TimerArmed = TRUE;
    RetryMs = delay;
}

static ULONG ClockRequests;
static ULONG ExSetTimerResolution(ULONG resolution, BOOLEAN set)
{
    CHECK(!LockDepth && resolution == (set ? 10000 : 0) && set == !ClockRequests);
    ClockRequests = set;
    return resolution;
}

static void KeCancelTimer(int *timer)
{
    CHECK((LockDepth == 2 || LockDepth == 0) && timer == &FixtureDma->WatchdogTimer);
    RetryMs = 0;
}

static int InterlockedExchange(int *target, int value)
{
    int previous = *target;
    *target = value;
    return previous;
}

static LONG64 InterlockedIncrement64(volatile LONG64 *target)
{
    return ++*target;
}

static LONG64 InterlockedAdd64(volatile LONG64 *target, LONG64 value)
{
    return *target += value;
}

static void IgnoreGpuLog(const char *format, ...) { (void)format; }
#define Ps4GpuLog(Level, ...) IgnoreGpuLog(__VA_ARGS__)
static KIRQL KeGetCurrentIrql(void) { return (KIRQL)LockDepth; }
static ULONGLONG KeQueryInterruptTime(void) { return DrainTime; }
static ULONGLONG KeQueryInterruptTimePrecise(PULONGLONG qpc)
{
    static ULONGLONG ticks;
    *qpc = ++ticks;
    return ticks;
}
static void KeFlushQueuedDpcs(void) { CHECK(!LockDepth); }
static void KeDelayExecutionThread(int mode, BOOLEAN alert, const LARGE_INTEGER *interval)
{
    CHECK(!LockDepth && mode == KernelMode && !alert && interval->QuadPart < 0);
    DrainTime += (ULONGLONG)-interval->QuadPart;
}

static NTSTATUS Ps4Gfx7CheckDrained(PPS4_GFX7_STATE gfx)
{
    CHECK(!LockDepth && gfx == &Gfx);
    CHECK(!FixtureDma->Initialized || FixtureDma->Resetting || !FixtureDma->Enabled);
    if (gfx->ComputeQueuePublished && !gfx->ComputeRing.Ready)
        return STATUS_DEVICE_NOT_READY;
    return DrainGfxStatus;
}

static NTSTATUS Ps4Gfx7StopComputeQueue(PPS4_GFX7_STATE gfx)
{
    CHECK(!LockDepth && gfx == &Gfx && gfx->ComputeQueuePublished);
    CHECK(!FixtureDma->Enabled && !ResourceReleases && !FixtureTransferOutstanding);
    ++StopMecAttempts;
    if (GartFailureDuringMecStop)
        FixtureDma->Gmc->GartMdlInvalidationFailed = TRUE;
    gfx->ComputeRing.Ready = FALSE;
    if (StopMecStatus == STATUS_SUCCESS)
        gfx->ComputeQueuePublished = FALSE;
    return StopMecStatus;
}

static NTSTATUS Ps4SdmaCheckDrained(PPS4_SDMA_STATE sdma)
{
    CHECK(!LockDepth && sdma == &Sdma);
    CHECK(!FixtureTransferOutstanding);
    return DrainSdmaStatus;
}

static NTSTATUS SdmaRecoveryStatus;
static unsigned SdmaRecoveryAttempts;
static ULONGLONG VidMmDoneAfterStartupRecovery;
static NTSTATUS Ps4SdmaRecoverVidMmFence(PPS4_SDMA_STATE sdma, ULONG instance, ULONGLONG fence, PBOOLEAN cancelled)
{
    if (TransferProbe && !TransferProbe->VidMmTransferQualified)
    {
        CHECK(sdma == TransferProbe->Sdma && instance == 1 && fence == 1 && TransferFence == fence);
        CHECK(DrainGfxStatus == STATUS_SUCCESS && !TransferProbe->VidMmTransferLock);
        ++SdmaRecoveryAttempts;
        *cancelled = SdmaRecoveryStatus == STATUS_SUCCESS;
        if (*cancelled)
            sdma->VidMmDone = VidMmDoneAfterStartupRecovery;
        return SdmaRecoveryStatus;
    }
    CHECK(sdma == &Sdma && instance == 1 && !LockDepth && FixtureDma->Resetting);
    CHECK(FixtureDma->VidMmTransferLock == 1 && sdma->Done == 6);
    if (FixtureDma->VidMmDirectSource.Size)
        CHECK(fence == TransferFence && sdma->VidMmDone < fence && DirectGartOwned);
    else if (FixtureDma->VidMmPendingFenceProbeSubmitted == Ps4SdmaVidMmAfterPrefix)
        CHECK(fence == 8 && fence == TransferFence && sdma->VidMmDone == fence - 1);
    else
        CHECK(fence == 7);
    ++SdmaRecoveryAttempts;
    *cancelled = SdmaRecoveryStatus == STATUS_SUCCESS;
    if (*cancelled)
        DrainSdmaStatus = STATUS_SUCCESS;
    return SdmaRecoveryStatus;
}

static void Ps4Gfx7RecoverFromTimeout(PPS4_GFX7_STATE gfx)
{
    CHECK(!LockDepth && gfx == &Gfx && FixtureDma->Resetting);
    Gfx.Done = Gfx.GfxRing.NextFence;
}

static NTSTATUS Ps4Gfx7ResetEngineForWddm(PPS4_GFX7_STATE gfx, PULONGLONG recovery)
{
    CHECK(!LockDepth && gfx == &Gfx && FixtureDma->Resetting);
    CHECK(recovery);
    ++GfxResetEngineAttempts;
    if (GfxResetEngineStatus != STATUS_SUCCESS)
        return GfxResetEngineStatus;
    gfx->GfxRing.NextFence++;
    gfx->Done = gfx->GfxRing.NextFence;
    gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
    DrainGfxStatus = STATUS_SUCCESS;
    *recovery = gfx->GfxRing.NextFence;
    return STATUS_SUCCESS;
}

static void ReleaseDmaResource(void)
{
    CHECK(DrainGfxStatus == STATUS_SUCCESS && DrainSdmaStatus == STATUS_SUCCESS);
    ResourceReleases++;
}

static BOOLEAN RetainGttFree;
static void TestGttFree(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC alloc)
{
    CHECK(gmc == FixtureDma->Gmc);
    if (!RetainGttFree)
    {
        ReleaseDmaResource();
        memset(alloc, 0, sizeof(*alloc));
    }
}
#define Ps4Gmc7GttFree(gmc, alloc) TestGttFree((gmc), (alloc))
static NTSTATUS SlabDetachStatus;
static NTSTATUS TestDetachWddmSlab(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC mapping)
{
    CHECK(gmc == FixtureDma->Gmc && mapping == &FixtureDma->SlabGart &&
          !FixtureDma->Enabled && !Gfx.ComputeQueuePublished);
    CHECK(DrainGfxStatus == STATUS_SUCCESS && DrainSdmaStatus == STATUS_SUCCESS);
    if (SlabDetachStatus == STATUS_SUCCESS)
    {
        ReleaseDmaResource();
        memset(mapping, 0, sizeof(*mapping));
    }
    return SlabDetachStatus;
}
#define ExFreePoolWithTag(alloc, tag) ReleaseDmaResource()
static NTSTATUS GartConfirmationStatus;
static NTSTATUS Ps4Gmc7ConfirmGartTlb(PPS4_GMC7_STATE gmc)
{
    CHECK(gmc->Initialized && !LockDepth && FixtureDma->Resetting && !FixtureDma->RestartReady);
    return GartConfirmationStatus;
}

static void QueueDpc(void *handle)
{
    CHECK(handle == &Device);
    Queues++;
}

static void NotifyDpc(void *handle)
{
    CHECK(LockDepth == 0 && handle == &Device);
    Drains++;
}

static void NotifyPreemption(void *handle,
        const DXGKARGCB_NOTIFY_INTERRUPT_DATA *data)
{
    CHECK(LockDepth == 0 && handle == &Device);
    CHECK(data->InterruptType == DXGK_INTERRUPT_DMA_PREEMPTED);
    CHECK(PreemptNoticeCount < RTL_NUMBER_OF(PreemptNotices));
    PreemptNotices[PreemptNoticeCount++] = (PREEMPT_NOTICE){
        .PreemptionFence = data->DmaPreempted.PreemptionFenceId,
        .LastCompletedFence = data->DmaPreempted.LastCompletedFenceId
    };
    CHECK(data->DmaPreempted.NodeOrdinal == 0 &&
          data->DmaPreempted.EngineOrdinal == 0);
}

static BOOLEAN Ps4IhDpc(IH_STATE *ih)
{
    CHECK(ih == &Context.Hw.Ih);
    return ih->Vsync;
}

static void SoftGpuPlatformNotifyVsync(PSOFTGPU_DEVICE device, BOOLEAN hardware)
{
    CHECK(device == &Device && hardware && FenceReads == 0);
    VsyncPulses++;
}

static void Ps4WddmDmaKickRetire(PPS4_WDDM_DMA_STATE wddm)
{
    CHECK(wddm == FixtureDma && VsyncPulses == 1);
    RetireKicks++;
}

static ULONG ProbeDrawCalls, ProbeDrawFailAt;
static ULONGLONG ProbeDrawAddress[2], ProbePredicateAddress[2];
static BOOLEAN ProbeDrawEmpty[2];

static NTSTATUS Ps4Gfx3dSubmitOcclusionProbeDrawLocked(PPS4_GFX3D_STATE state,
    ULONGLONG address, ULONGLONG predicate, ULONGLONG draw_auto, ULONG offset, ULONG stride,
    BOOLEAN empty, PULONGLONG fence)
{
    ULONG call = ProbeDrawCalls++;
    CHECK(!draw_auto && !offset && !stride);
    CHECK(call < RTL_NUMBER_OF(ProbeDrawAddress));
    if (call != 0)
        CHECK(state->SlotFence[3] == 41 && !state->SlotIsCompute[3]);
    ProbeDrawAddress[call] = address;
    ProbePredicateAddress[call] = predicate;
    ProbeDrawEmpty[call] = empty;
    if (call == ProbeDrawFailAt)
        return STATUS_IO_TIMEOUT;
    *fence = 41 + call;
    return STATUS_SUCCESS;
}

/* DMA implementation */

#include "ps4_gfx7_advanced_packets.h"

static void Reset(ULONG head)
{
    memset(&Pending, 0, sizeof(Pending));
    Gfx = Sdma = (HW_RING){.Initialized = TRUE};
    Device = (SOFTGPU_DEVICE){.PlatformContext = &Context,
        .DxgkInterface = {.DeviceHandle = &Device, .DxgkCbQueueDpc = QueueDpc,
                          .DxgkCbNotifyDpc = NotifyDpc}};
    Context.Hw.Ih = (IH_STATE){.Initialized = TRUE, .Enabled = TRUE};
    *FixtureDma = (PS4_WDDM_DMA_STATE){.Enabled = TRUE, .TimerInitialized = TRUE, .Gfx = &Gfx, .Sdma = &Sdma,
        .PendingHead = head, .PendingTail = head, .PendingRing = Pending.Slots};
    Attempts = Queues = Drains = NoticeCount = HandOffs = Emits = FenceReads = RetryMs = 0;
    PreemptNoticeCount = 0;
    VsyncPulses = RetireKicks = 0;
    DrainGfxStatus = DrainSdmaStatus = STATUS_SUCCESS;
    StopMecStatus = STATUS_SUCCESS;
    StopMecAttempts = 0;
    GfxResetEngineStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineAttempts = 0;
    SdmaRecoveryStatus = STATUS_DEVICE_BUSY;
    SdmaRecoveryAttempts = 0;
    GartConfirmationStatus = STATUS_SUCCESS;
    SlabDetachStatus = STATUS_SUCCESS;
    RetainGttFree = FALSE;
    DrainTime = ResourceReleases = 0;
    VirtualCopyReleases = 0;
    FixtureTransferOutstanding = FALSE;
    NotifySucceeds = TRUE;
    EmitStatus = STATUS_SUCCESS;
    EmitScript = NULL;
    memset(EmitFences, 0, sizeof(EmitFences));
}

static void AddSlot(ULONG fence, PS4_WDDM_SLOT_STATE state, PS4_WDDM_ENGINE engine,
        ULONGLONG hw_fence, ULONG next, BOOLEAN is_ps43d)
{
    CHECK(FixtureDma->PendingTail - FixtureDma->PendingHead < PS4_WDDM_PENDING_RING_SIZE);
    FixtureDma->PendingRing[FixtureDma->PendingTail % PS4_WDDM_PENDING_RING_SIZE] = (PS4_WDDM_PENDING_SLOT){
        .State = state, .Engine = engine, .WddmFenceId = fence, .HwFence = hw_fence,
        .DmaPhys = 1, .DmaVa = (const UCHAR *)&Pending, .StartOffset = 8, .NextOffset = next, .EndOffset = 16};
    *Ps4WddmSlotIsPs43dPtr(FixtureDma, FixtureDma->PendingTail++) = is_ps43d;
}

static void TestQueryWddmState(void)
{
    PS4GPU_ESCAPE_QUERY_WDDM_STATE state;

    Reset(3);
    FixtureDma->Initialized = FixtureDma->Resetting = FixtureDma->RestartReady = TRUE;
    FixtureDma->FaultReported = FixtureDma->SwHandoffActive = TRUE;
    FixtureDma->FaultedFence = 55;
    FixtureDma->FaultStatus = STATUS_DEVICE_HARDWARE_ERROR;
    FixtureDma->SwHandoffFence = 54;
    FixtureDma->LastSdmaFence = 8;
    FixtureDma->LastGfxFence = 9;
    FixtureDma->HwSubmits = 10;
    FixtureDma->QueuedHwPumps = 11;
    FixtureDma->DeferredSoftGpu = 12;
    FixtureDma->WatchdogTicks = 13;
    FixtureDma->DmaFaults = 14;
    FixtureDma->TdrResets = 15;
    FixtureDma->PreemptionRequests = 16;
    FixtureDma->PreemptionsCompleted = 17;
    Gfx.EngineResets = 18;
    Gfx.GfxRing.NextFence = 20;
    Gfx.GfxRing.CompletedFence = 19;
    Sdma.Engine[0].NextFence = 30;
    Sdma.Engine[0].CompletedFence = 29;
    AddSlot(55, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);

    Ps4WddmDmaQueryState(FixtureDma, &state);

    CHECK(state.Version == PS4GPU_WDDM_STATE_VERSION);
    CHECK(state.StateFlags == (PS4GPU_WDDM_STATE_INITIALIZED |
                               PS4GPU_WDDM_STATE_ENABLED |
                               PS4GPU_WDDM_STATE_RESETTING |
                               PS4GPU_WDDM_STATE_RESTART_READY |
                               PS4GPU_WDDM_STATE_FAULT_REPORTED |
                               PS4GPU_WDDM_STATE_SW_HANDOFF));
    CHECK(state.PendingHead == 3 && state.PendingTail == 4 && state.PendingCount == 1);
    CHECK(state.HeadState == Ps4WddmSlotHwInFlight && state.HeadEngine == Ps4WddmEngineGfx);
    CHECK(state.HeadWddmFence == 55 && state.HeadHwFence == 9);
    CHECK(state.FaultedFence == 55 && state.FaultStatus == STATUS_DEVICE_HARDWARE_ERROR);
    CHECK(state.SwHandoffFence == 54 && state.LastSdmaFence == 8 && state.LastGfxFence == 9);
    CHECK(state.GfxEngineResets == 18);
    CHECK(state.GfxRingNextFence == 20 && state.GfxRingCompletedFence == 19);
    CHECK(state.SdmaNextFence == 30 && state.SdmaCompletedFence == 29);
    CHECK(state.HwSubmits == 10 && state.QueuedHwPumps == 11 &&
          state.DeferredSoftGpu == 12 && state.WatchdogTicks == 13 &&
          state.DmaFaults == 14 && state.TdrResets == 15 &&
          state.PreemptionRequests == 16 && state.PreemptionsCompleted == 17);
}

static void Pump(void)
{
    Ps4WddmDmaProcessDpc(FixtureDma, &Device);
    CHECK(!LockDepth);
}

static PS4GPU_ESCAPE_QUERY_WDDM_TIMES QueryTimes(void)
{
    PS4GPU_ESCAPE_QUERY_WDDM_TIMES times = {0};
    KIRQL irql;

    KeAcquireSpinLock(&Device.FenceLock, &irql);
    CHECK(Ps4WddmDmaQueryTimes(FixtureDma, &times) == STATUS_SUCCESS);
    KeReleaseSpinLock(&Device.FenceLock, irql);
    return times;
}

static void StartGpuWork(ULONGLONG fence)
{
    LockDepth = 2;
    Ps4WddmTimesStartLocked(FixtureDma);
    LockDepth = 0;
    FixtureDma->LastGfxFence = fence;
}

static void TestWddmTimes(void)
{
    PS4GPU_ESCAPE_QUERY_WDDM_TIMES times = {0};
    PS4GPU_ESCAPE_QUERY_WDDM_COUNTS counts = {0};
    KIRQL irql;

    /* Nothing is read or counted before the first query. */
    Reset(0);
    QpcTicks = 1000;
    CHECK(Ps4WddmDmaQueryTimes(FixtureDma, &times) == STATUS_DEVICE_NOT_READY);
    FixtureDma->Initialized = TRUE;
    StartGpuWork(1);
    Pump();
    CHECK(Ps4WddmTimesBegin(FixtureDma) == 0 && !FenceReads && !FixtureDma->Times.Starts);
    Gfx.Done = 1;
    times = QueryTimes();
    CHECK(!times.GpuBusyUs && !times.GpuUnsureUs && !times.GpuStarts);

    /* Two overlapping IBs: 100 us busy, then 50 us in which the last one completed. */
    QpcTicks += 500;
    StartGpuWork(2);
    QpcTicks += 80;
    StartGpuWork(3);
    QpcTicks += 120;
    Gfx.Done = 2;
    Pump();
    QpcTicks += 100;
    Gfx.Done = 3;
    Pump();
    QpcTicks += 4000; /* Idle time does not count. */
    Pump();
    times = QueryTimes();
    CHECK(times.GpuBusyUs == 100 && times.GpuUnsureUs == 50 && times.GpuStarts == 1);

    LockDepth = 2;
    FixtureDma->Times.StallCause = Ps4WddmStallSlots;
    Ps4WddmTimesEmittedLocked(FixtureDma, QpcTicks - 60, TRUE);
    FixtureDma->Times.StallCause = Ps4WddmStallStream;
    Ps4WddmTimesEmittedLocked(FixtureDma, QpcTicks - 20, FALSE);
    Ps4WddmTimesEmittedLocked(FixtureDma, 0, TRUE);
    LockDepth = 0;
    FixtureDma->Times.RenderTicks = 14;
    times = QueryTimes();
    CHECK(times.EmitUs == 40 && times.Stalls == 1 && times.RenderUs == 7);

    /* The other query has the causes of the same stalls, and starts the counters too. */
    LockDepth = 2;
    for (ULONG cause = 0; cause < Ps4WddmStallCount; ++cause)
        for (ULONG i = 0; i < cause; ++i)
        {
            FixtureDma->Times.StallCause = cause;
            Ps4WddmTimesEmittedLocked(FixtureDma, QpcTicks, TRUE);
        }
    LockDepth = 0;
    Ps4WddmDmaCountPresentCopy(FixtureDma, QpcTicks - 600);
    Ps4WddmDmaCountPresentCopy(FixtureDma, 0);
    KeAcquireSpinLock(&Device.FenceLock, &irql);
    CHECK(Ps4WddmDmaQueryCounts(FixtureDma, &counts) == STATUS_SUCCESS);
    KeReleaseSpinLock(&Device.FenceLock, irql);
    CHECK(counts.StallsEngine == 0 && counts.StallsSlots == 2 && counts.StallsRing == 2 &&
          counts.StallsStream == 3 && counts.StallsOther == 4 && QueryTimes().Stalls == 11);
    CHECK(counts.PresentCopies == 1 && counts.PresentWaitUs == 300);
    FixtureDma->Times.Enabled = 0;
    KeAcquireSpinLock(&Device.FenceLock, &irql);
    CHECK(Ps4WddmDmaQueryCounts(FixtureDma, &counts) == STATUS_SUCCESS && FixtureDma->Times.Enabled);
    FixtureDma->Initialized = FALSE;
    CHECK(Ps4WddmDmaQueryCounts(FixtureDma, &counts) == STATUS_DEVICE_NOT_READY);
    KeReleaseSpinLock(&Device.FenceLock, irql);
}

static void TestDpcRetireBudget(void)
{
    Reset(0);
    for (ULONG i = 0; i < PS4_WDDM_DPC_MAX_RETIRES + 1; ++i)
        AddSlot(i + 1, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx,
                i + 1, 16, TRUE);
    for (ULONG i = 0; i < PS4_WDDM_DPC_MAX_RETIRES; ++i)
    {
        Pending.Slots[i].VirtualDmaCopy =
            (PVOID)(uintptr_t)(0x1000UL + i);
        Pending.Slots[i].VirtualDmaCopySize = 0x100;
    }
    Gfx.Done = PS4_WDDM_DPC_MAX_RETIRES + 1;
    Sdma.Done = PS4_WDDM_DPC_MAX_RETIRES + 1;
    VsyncPulses = 1;

    Pump();

    CHECK(FixtureDma->PendingHead == PS4_WDDM_DPC_MAX_RETIRES);
    CHECK(FixtureDma->PendingTail == PS4_WDDM_DPC_MAX_RETIRES + 1);
    CHECK(NoticeCount == 1 && RetireKicks == 1);
    CHECK(VirtualCopyReleases == PS4_WDDM_DPC_MAX_RETIRES);
    CHECK(Pending.Slots[0].VirtualDmaCopy == NULL &&
          Pending.Slots[1].VirtualDmaCopy == NULL);
    CHECK(Pending.Slots[2].VirtualDmaCopy == NULL);
}

static void TestFailedDrainRetainsOwnership(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = FixtureDma->BounceAllocated = TRUE;
    FixtureDma->SlabGart.GpuMcAddr = 0x1000;
    FixtureDma->GfxIbSlotFence[0] = 7;
    FixtureDma->VidMmTransferCompletedDirections = 3;
    AddSlot(42, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 7, 16, true);
    Gfx.GfxRing.NextFence = 7;
    Device.Resetting = TRUE;
    DrainGfxStatus = STATUS_DEVICE_BUSY;

    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_IO_TIMEOUT);
    CHECK(Gfx.Done == 7); /* A successful wave-kill/fence still isn't idle proof. */
    CHECK(FixtureDma->Resetting && !FixtureDma->RestartReady);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
    CHECK(FixtureDma->PendingTail == 1 && Pending.Slots[0].HwFence == 7);
    CHECK(FixtureDma->GfxIbSlotFence[0] == 7 && !ResourceReleases);

    DrainGfxStatus = STATUS_SUCCESS;
    GartConfirmationStatus = STATUS_IO_TIMEOUT;
    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_IO_TIMEOUT);
    CHECK(FixtureDma->Resetting && !FixtureDma->RestartReady && !FixtureDma->TdrResets);
    CHECK(FixtureDma->VidMmTransferCompletedDirections == 3);
    CHECK(FixtureDma->PendingTail == 1 && Pending.Slots[0].HwFence == 7);
    CHECK(FixtureDma->GfxIbSlotFence[0] == 7 && !ResourceReleases);

    Gfx.ComputeQueuePublished = Gfx.ComputeRing.Ready = TRUE;
    DrainSdmaStatus = STATUS_DEVICE_NOT_READY;
    Device.Stopped = TRUE;
    Ps4WddmRaiseClock(FixtureDma, TRUE);
    Ps4WddmRaiseClock(FixtureDma, TRUE);
    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(!FixtureDma->Enabled && FixtureDma->Initialized && !ResourceReleases);
    CHECK(FixtureDma->SlabGart.GpuMcAddr == 0x1000 && FixtureDma->PendingRing == Pending.Slots);
    CHECK(Gfx.ComputeRing.Ready && !StopMecAttempts);

    DrainSdmaStatus = STATUS_SUCCESS;
    StopMecStatus = STATUS_IO_TIMEOUT;
    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_IO_TIMEOUT);
    CHECK(!Gfx.ComputeRing.Ready && Gfx.ComputeQueuePublished && StopMecAttempts == 1);
    CHECK(FixtureDma->Initialized && !ResourceReleases && ClockRequests);
    CHECK(FixtureDma->SlabGart.GpuMcAddr == 0x1000 && FixtureDma->PendingRing == Pending.Slots);

    StopMecStatus = STATUS_SUCCESS;
    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_SUCCESS);
    CHECK(!Gfx.ComputeQueuePublished && StopMecAttempts == 2);
    CHECK(!FixtureDma->Initialized && FixtureDma->PendingRing == NULL && ResourceReleases == 4);
    CHECK(!FixtureDma->ClockRaised && !ClockRequests);
}

static void TestFailedSlabDetachRetainsOwnership(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = FixtureDma->BounceAllocated = TRUE;
    FixtureDma->SlabGart.GpuMcAddr = 0x1000;
    Device.Stopped = TRUE;
    SlabDetachStatus = STATUS_IO_TIMEOUT;

    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_IO_TIMEOUT);
    CHECK(!FixtureDma->Enabled && FixtureDma->Initialized && !ResourceReleases);
    CHECK(FixtureDma->SlabGart.GpuMcAddr == 0x1000 && FixtureDma->PendingRing == Pending.Slots);
}

static void TestFailedGttFreeRetainsOwnership(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = FixtureDma->BounceAllocated = TRUE;
    FixtureDma->GfxIbPool.Size = 4096;
    Device.Stopped = TRUE;
    RetainGttFree = TRUE;

    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->Initialized && FixtureDma->Gfx3dReady &&
          FixtureDma->BounceAllocated && FixtureDma->GfxIbPool.Size == 4096 &&
          FixtureDma->PendingRing == Pending.Slots && !ResourceReleases);
}

static void TestGartQuarantineBlocksShutdown(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .GartMdlInvalidationFailed = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->BounceAllocated = TRUE;
    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->Initialized && FixtureDma->BounceAllocated &&
          FixtureDma->PendingRing == Pending.Slots && !ResourceReleases);

    gmc.GartMdlInvalidationFailed = FALSE;
    FixtureDma->Initialized = FALSE;
    FixtureDma->SlabMapUncertain = TRUE;
    CHECK(Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(Ps4WddmDmaQuiesceForWarmRestart(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_BUSY);
    CHECK(FixtureDma->SlabMapUncertain && !ResourceReleases);
}

static void TestWarmRestartKeepsDmaBacking(void)
{
    for (unsigned trial = 0; trial < 4; ++trial)
    {
        PS4_GMC7_STATE gmc = {.Initialized = TRUE};
        Reset(0);
        FixtureDma->Initialized = TRUE;
        FixtureDma->Gmc = &gmc;
        FixtureDma->Gfx3dReady = FixtureDma->BounceAllocated = TRUE;
        FixtureDma->SlabGart.GpuMcAddr = 0x1000;
        FixtureDma->GfxIbSlotFence[0] = 7;
        FixtureDma->RestartReady = FixtureDma->TimerArmed = TRUE;
        Gfx.ComputeQueuePublished = TRUE;
        Gfx.ComputeRing.Ready = trial != 3;
        FixtureTransferOutstanding = trial == 1;
        if (trial == 2)
            StopMecStatus = STATUS_IO_TIMEOUT;

        CHECK(Ps4WddmDmaQuiesceForWarmRestart(FixtureDma, &Gfx, &Sdma) ==
              (trial == 0 ? STATUS_SUCCESS :
               trial == 3 ? STATUS_DEVICE_NOT_READY : STATUS_IO_TIMEOUT));
        CHECK(!FixtureDma->Enabled && !FixtureDma->RestartReady && !FixtureDma->TimerArmed);
        CHECK(StopMecAttempts == (trial == 0 || trial == 2));
        CHECK(Gfx.ComputeQueuePublished == (trial != 0));
        CHECK(!FixtureTransferOutstanding && (FixtureDma->VidMmTransferUnretiredFence == 7) == (trial == 1));
        CHECK(FixtureDma->Initialized && FixtureDma->Gfx3dReady && FixtureDma->BounceAllocated);
        CHECK(FixtureDma->SlabGart.GpuMcAddr == 0x1000 && FixtureDma->PendingRing == Pending.Slots);
        CHECK(FixtureDma->GfxIbSlotFence[0] == 7 && !ResourceReleases && !SdmaRecoveryAttempts);
    }
}

static void TestWarmRestartRejectsGartQuarantine(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .GartMdlInvalidationFailed = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->RestartReady = TRUE;
    CHECK(Ps4WddmDmaQuiesceForWarmRestart(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(!FixtureDma->Enabled && !FixtureDma->RestartReady && !ResourceReleases);

    Reset(0);
    gmc.GartMdlInvalidationFailed = FALSE;
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    Gfx.ComputeQueuePublished = Gfx.ComputeRing.Ready = TRUE;
    GartFailureDuringMecStop = TRUE;
    CHECK(Ps4WddmDmaQuiesceForWarmRestart(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_NOT_READY);
    CHECK(gmc.GartMdlInvalidationFailed && !FixtureDma->Enabled && !ResourceReleases);
    GartFailureDuringMecStop = FALSE;
}

static void TestSuccessfulDrainAllowsSingleRestart(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(3);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->GfxIbSlotFence[0] = 9;
    FixtureDma->VidMmTransferCompletedDirections = 3;
    AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Device.Resetting = TRUE;

    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_SUCCESS);
    CHECK(FixtureDma->Resetting && FixtureDma->RestartReady && FixtureDma->TdrResets == 1);
    CHECK(FixtureDma->VidMmTransferCompletedDirections == 0);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 0);
    CHECK(FixtureDma->GfxIbSlotFence[0] == 0 && !ResourceReleases);
    gmc.GartMdlInvalidationFailed = TRUE;
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->Resetting && FixtureDma->RestartReady);
    gmc.GartMdlInvalidationFailed = FALSE;
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);
    CHECK(!FixtureDma->Resetting && !FixtureDma->RestartReady);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
}

static void TestFailedGfxDrainUsesEngineReset(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = TRUE;
    AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Gfx.GfxRing.NextFence = 9;
    Gfx.Done = 8;
    Device.Resetting = TRUE;
    DrainGfxStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineStatus = STATUS_SUCCESS;

    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_SUCCESS);
    CHECK(GfxResetEngineAttempts == 1 && Gfx.GfxRing.NextFence == 10 &&
          Gfx.GfxRing.CompletedFence == 10);
    CHECK(FixtureDma->RestartReady && FixtureDma->TdrResets == 1);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 0);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);
    CHECK(!FixtureDma->Resetting && !FixtureDma->RestartReady);
}

static void TestFailedGfxResetRetainsOwnership(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = TRUE;
    AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Gfx.GfxRing.NextFence = 9;
    Gfx.Done = 8;
    Device.Resetting = TRUE;
    DrainGfxStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineStatus = STATUS_IO_TIMEOUT;

    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) ==
          STATUS_IO_TIMEOUT);
    CHECK(GfxResetEngineAttempts == 1);
    CHECK(!FixtureDma->RestartReady && FixtureDma->Resetting);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 1);
    CHECK(!ResourceReleases);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
}

static void TestResumeAfterPower(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    Reset(0);
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Enabled = FALSE;
    gmc.GartMdlInvalidationFailed = TRUE;
    CHECK(Ps4WddmDmaResumeAfterPower(FixtureDma) == STATUS_DEVICE_NOT_READY);
    CHECK(!FixtureDma->Enabled);
    gmc.GartMdlInvalidationFailed = FALSE;
    CHECK(Ps4WddmDmaResumeAfterPower(FixtureDma) == STATUS_SUCCESS);
    CHECK(FixtureDma->Enabled);

    FixtureDma->Enabled = FALSE;
    FixtureDma->FaultedFence = 71;
    CHECK(Ps4WddmDmaResumeAfterPower(FixtureDma) == STATUS_DEVICE_NOT_READY);
    CHECK(!FixtureDma->Enabled);
}

static void TestPreemptionUsesResetAndNotify(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    DXGKARG_PREEMPTCOMMAND preempt = {
        .NodeOrdinal = 0, .EngineOrdinal = 0, .PreemptionFenceId = 77
    };

    Reset(0);
    FixtureDma->Device = &Device;
    FixtureDma->Initialized = FixtureDma->Enabled = TRUE;
    FixtureDma->Gmc = &gmc;
    FixtureDma->Gfx3dReady = TRUE;
    Device.Engines[0].CompletedFence = 51;
    Device.DxgkInterface.DxgkCbNotifyInterrupt = NotifyPreemption;
    AddSlot(51, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 8, 16, true);
    AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Gfx.GfxRing.NextFence = 9;
    Gfx.Done = 8;
    DrainGfxStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineStatus = STATUS_SUCCESS;

    CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) == STATUS_SUCCESS);
    CHECK(PreemptNoticeCount == 1);
    CHECK(PreemptNotices[0].PreemptionFence == 77 &&
          PreemptNotices[0].LastCompletedFence == 51);
    CHECK(!FixtureDma->Resetting && !FixtureDma->RestartReady &&
          !FixtureDma->Preempting && !FixtureDma->PreemptionFenceId);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 0);
    CHECK(FixtureDma->TdrResets == 0 &&
          FixtureDma->PreemptionRequests == 1 &&
          FixtureDma->PreemptionsCompleted == 1 &&
          GfxResetEngineAttempts == 1);
}

/* A GFX reset would release the copies that wait for the aborted draws. */
static void TestPreemptionDrainsEngineWaits(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    DXGKARG_PREEMPTCOMMAND preempt = {
        .NodeOrdinal = 0, .EngineOrdinal = 0, .PreemptionFenceId = 80
    };

    for (unsigned i = 0; i < 6; ++i)
    {
        const BOOLEAN copy_waits = i % 3 == 0, draw_waits = i % 3 == 1, hangs = i < 3;
        const BOOLEAN outstanding = copy_waits || draw_waits;

        Reset(0);
        FixtureDma->Device = &Device;
        FixtureDma->Initialized = TRUE;
        FixtureDma->Gmc = &gmc;
        Device.Engines[0].CompletedFence = 70;
        Device.DxgkInterface.DxgkCbNotifyInterrupt = NotifyPreemption;
        AddSlot(71, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, TRUE);
        AddSlot(72, Ps4WddmSlotHwInFlight, Ps4WddmEngineSdma, 5, 16, TRUE);
        Gfx.GfxRing.NextFence = 9;
        Gfx.Done = 8;
        Sdma.Done = 4;
        /* Waits that are over do not count. */
        FixtureDma->WaitingSdmaFence = copy_waits ? 5 : 4;
        FixtureDma->WaitingGfxFence = draw_waits ? 9 : 8;
        DrainGfxStatus = hangs ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
        GfxResetEngineStatus = STATUS_SUCCESS;

        if (outstanding && hangs)
        {
            /* The node stays closed with all its work until TDR resets it. */
            CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) == STATUS_IO_TIMEOUT);
            CHECK(!GfxResetEngineAttempts && !PreemptNoticeCount && FixtureDma->Resetting &&
                  !FixtureDma->RestartReady && FixtureDma->PendingTail - FixtureDma->PendingHead == 2);
            CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_SUCCESS);
            CHECK(GfxResetEngineAttempts == 1 && FixtureDma->TdrResets == 1);
            CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);
            CHECK(!FixtureDma->Resetting && !FixtureDma->Preempting);
            continue;
        }
        CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) == STATUS_SUCCESS);
        CHECK(GfxResetEngineAttempts == (outstanding ? 0 : 1) && PreemptNoticeCount == 1);
        CHECK(!FixtureDma->Resetting && FixtureDma->PreemptionsCompleted == 1);
    }
}

static void TestPreemptionRejectsUnpublishedCompletedPrefix(void)
{
    DXGKARG_PREEMPTCOMMAND preempt = {
        .NodeOrdinal = 0, .EngineOrdinal = 0, .PreemptionFenceId = 78
    };

    Reset(0);
    FixtureDma->Device = &Device;
    FixtureDma->Initialized = TRUE;
    Device.Engines[0].CompletedFence = 60;
    AddSlot(61, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 8, 16, true);
    Gfx.Done = 8;
    NotifySucceeds = FALSE;

    CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) ==
          STATUS_DEVICE_PROTOCOL_ERROR);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 1);
    CHECK(!FixtureDma->Resetting && !FixtureDma->Preempting &&
          FixtureDma->PreemptionRequests == 0);
    CHECK(GfxResetEngineAttempts == 0);
}

static void TestPreemptionNotificationFailureLeavesNodeQuiesced(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    DXGKARG_PREEMPTCOMMAND preempt = {
        .NodeOrdinal = 0, .EngineOrdinal = 0, .PreemptionFenceId = 79
    };

    Reset(0);
    FixtureDma->Device = &Device;
    FixtureDma->Initialized = TRUE;
    FixtureDma->Gmc = &gmc;
    Device.Engines[0].CompletedFence = 61;
    AddSlot(62, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Gfx.GfxRing.NextFence = 9;
    Gfx.Done = 8;
    DrainGfxStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineStatus = STATUS_SUCCESS;

    CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) ==
          STATUS_DEVICE_PROTOCOL_ERROR);
    CHECK(FixtureDma->Resetting && FixtureDma->Preempting &&
          FixtureDma->RestartReady &&
          FixtureDma->PreemptionFenceId == 79);
    CHECK(FixtureDma->PreemptionRequests == 1 &&
          FixtureDma->PreemptionsCompleted == 0 &&
          FixtureDma->TdrResets == 0);
    CHECK(Ps4WddmDmaPreemptCommand(FixtureDma, &Device, &preempt) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->PreemptionRequests == 1);
}

static void TestResetEngineReturnsAbortedFence(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    DXGKARG_RESETENGINE reset = {.NodeOrdinal = 0, .EngineOrdinal = 0};

    Reset(0);
    FixtureDma->Device = &Device;
    FixtureDma->Initialized = FixtureDma->Enabled = TRUE;
    FixtureDma->Gmc = &gmc;
    Device.Engines[0].CurrentFence = 63;
    AddSlot(63, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 10, 16, true);
    Gfx.GfxRing.NextFence = 10;
    Gfx.Done = 9;
    DrainGfxStatus = STATUS_IO_TIMEOUT;
    GfxResetEngineStatus = STATUS_SUCCESS;

    CHECK(Ps4WddmDmaResetEngine(FixtureDma, &Device, &reset) == STATUS_SUCCESS);
    CHECK(reset.LastAbortedFenceId == 63);
    CHECK(!Ps4WddmDmaEngineResponsive(NULL));
    CHECK(Ps4WddmDmaEngineResponsive(FixtureDma));
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 0);
    CHECK(!FixtureDma->Resetting && !FixtureDma->RestartReady);
}

static void TestDrainWaitsForAdmittedVidMmCopy(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};

    for (unsigned stop = 0; stop < 2; ++stop)
    {
        Reset(0);
        FixtureDma->Initialized = TRUE;
        FixtureDma->Gmc = &gmc;
        FixtureTransferOutstanding = TRUE;
        AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
        Device.Stopped = stop != 0;
        Device.Resetting = !Device.Stopped;

        CHECK((stop ? Ps4WddmDmaShutdown(FixtureDma, &Gfx, &Sdma) :
                      Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma)) == STATUS_IO_TIMEOUT);
        CHECK(!FixtureTransferOutstanding && FixtureDma->VidMmTransferUnretiredFence == 7);
        CHECK(FixtureDma->PendingTail == 1 && !FixtureDma->RestartReady && !ResourceReleases);
    }
}

static void TestTdrRetiresCancelledVidMmCopy(void)
{
    for (unsigned trial = 0; trial < 3; ++trial)
    {
        PS4_GMC7_STATE gmc = {.Initialized = TRUE};
        Reset(0);
        FixtureDma->Initialized = TRUE;
        FixtureDma->Gmc = &gmc;
        FixtureDma->VidMmTransferQualified = TRUE;
        FixtureDma->VidMmTransferUnretiredFence = 7;
        DrainSdmaStatus = STATUS_DEVICE_BUSY;
        Sdma.Done = 6;
        Device.Resetting = TRUE;
        AddSlot(52, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
        if (trial != 0)
            SdmaRecoveryStatus = STATUS_SUCCESS;
        if (trial == 1)
            GartConfirmationStatus = STATUS_DEVICE_NOT_READY;

        CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) ==
              (trial == 0 ? STATUS_IO_TIMEOUT : trial == 1 ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS));
        CHECK(SdmaRecoveryAttempts == 1 && Sdma.Done == 6 && FixtureDma->VidMmTransferUnretiredFence == 7);
        CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
        if (trial == 0)
            CHECK(!FixtureDma->VidMmTransferCancelled);
        else
            CHECK(Ps4WddmDmaRetireVidMmTransfer(FixtureDma) == (trial == 2));
        if (trial == 2)
        {
            CHECK(!FixtureDma->VidMmTransferUnretiredFence && !FixtureDma->PendingTail);
            CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);
        }
        else
            CHECK(FixtureDma->VidMmTransferUnretiredFence == 7 && FixtureDma->PendingTail == 1);
    }
}

static void TestVblankWithPendingDma(void)
{
    Reset(0);
    AddSlot(42, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, true);
    Gfx.Done = 9;
    Context.Hw.Ih.Vsync = TRUE;
    SoftGpuPlatformDpcRoutine(&Device);
    CHECK(VsyncPulses == 1 && RetireKicks == 1 && NoticeCount == 0);
    Pump();
    CHECK(NoticeCount == 1 && Notices[0].Fence == 42);

    Reset(0);
    AddSlot(43, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 10, 16, true);
    Gfx.Done = 10;
    SoftGpuPlatformDpcRoutine(&Device);
    CHECK(VsyncPulses == 0 && RetireKicks == 0 && NoticeCount == 1 && Notices[0].Fence == 43);

    Reset(0);
    Context.Hw.Ih.Enabled = FALSE;
    Context.Hw.Ih.Vsync = TRUE;
    FixtureDma->Enabled = FALSE;
    SoftGpuPlatformDpcRoutine(&Device);
    CHECK(VsyncPulses == 0 && RetireKicks == 0 && NoticeCount == 0);
}

static ULONG Reclaim(void)
{
    KIRQL fence_irql, wddm_irql;
    ULONG reclaimed;

    KeAcquireSpinLock(&Device.FenceLock, &fence_irql);
    KeAcquireSpinLock(&FixtureDma->Lock, &wddm_irql);
    reclaimed = Ps4WddmReclaimCompletedHeadLocked(FixtureDma, &Device);
    KeReleaseSpinLock(&FixtureDma->Lock, wddm_irql);
    KeReleaseSpinLock(&Device.FenceLock, fence_irql);
    return reclaimed;
}

static void CheckNotice(unsigned index, ULONG fence, NTSTATUS status)
{
    CHECK(index < NoticeCount && Notices[index].Fence == fence && Notices[index].Status == status);
}

static void TestEmptyQueue(void)
{
    Reset(0);
    FixtureDma->PendingNotifyDpc = 1;
    FixtureDma->TimerArmed = TRUE;
    RetryMs = WATCHDOG_MS;
    Pump();
    CHECK(FenceReads == 0 && Drains == 1 && !FixtureDma->TimerArmed && RetryMs == 0);

    FixtureDma->FaultedFence = 1;
    FixtureDma->FaultStatus = STATUS_INSUFFICIENT_RESOURCES;
    Pump();
    CheckNotice(0, 1, STATUS_INSUFFICIENT_RESOURCES);
    Pump();
    CHECK(FenceReads == 0 && Attempts == 1 && Drains == 2);
}

static void TestFifoAndRetry(void)
{
    Reset(UINT32_MAX);
    AddSlot(UINT32_MAX, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 9, 16, TRUE);
    AddSlot(1, Ps4WddmSlotHwInFlight, Ps4WddmEngineNone, 0, 16, FALSE);
    Sdma.Done = 20;
    Pump();
    CHECK(FixtureDma->PendingHead == UINT32_MAX && NoticeCount == 0 && RetryMs == WATCHDOG_MS);

    Gfx.Done = 9;
    NotifySucceeds = FALSE;
    CHECK(Reclaim() == 0 && FixtureDma->PendingHead == UINT32_MAX && Queues == 0);
    Pump();
    CHECK(FixtureDma->PendingHead == UINT32_MAX && Pending.Flags[3] && Pending.Slots[0].State == Ps4WddmSlotHwInFlight);
    CHECK(NoticeCount == 0 && Drains == 0 && Attempts == 2 && RetryMs == PS4_WDDM_PUMP_MS);

    NotifySucceeds = TRUE;
    CHECK(Reclaim() == 2 && FixtureDma->PendingHead == FixtureDma->PendingTail && Queues == 1);
    CHECK(Pending.Slots[3].State == Ps4WddmSlotFree && !Pending.Flags[3]);
    CHECK(Pending.Slots[0].State == Ps4WddmSlotFree && !Pending.Flags[0]);
    Pump();
    Pump();
    CheckNotice(0, 1, STATUS_SUCCESS);
    CHECK(NoticeCount == 1 && Drains == 1 && RetryMs == 0);
}

static void TestPartialAndHandoff(void)
{
    Reset(0);
    AddSlot(10, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 7, 8, TRUE);
    AddSlot(11, Ps4WddmSlotQueuedSoftGpu, Ps4WddmEngineNone, 0, 8, FALSE);
    AddSlot(12, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 8, TRUE);
    Pending.Slots[0].StartOffset = 0;
    Gfx.Done = 7;
    CHECK(Reclaim() == 0 && FixtureDma->PendingHead == 0);
    Pump();
    CHECK(Emits == 1 && HandOffs == 0 && NoticeCount == 0 && FixtureDma->PendingHead == 0);
    CHECK(Pending.Slots[0].Engine == Ps4WddmEngineSdma && Pending.Slots[0].HwFence == 6);
    Sdma.Done = 6;
    Pump();
    CheckNotice(0, 10, STATUS_SUCCESS);
    CHECK(Emits == 1 && HandOffs == 1 && FixtureDma->PendingHead == 2);
    Pump();
    CHECK(Emits == 1 && HandOffs == 1 && NoticeCount == 1 && FixtureDma->PendingHead == 2);
    FixtureDma->SwBusy = FALSE;
    Pump();
    CHECK(Emits == 2 && NoticeCount == 1 && FixtureDma->PendingHead == 2);
    Pump();
    CheckNotice(1, 12, STATUS_SUCCESS);
    CHECK(FixtureDma->PendingHead == 3 && Drains == 2);
}

/* A queue of slots with this many chunks each, and what their emissions do. */
static void StartWaitCase(BOOLEAN engine_wait, const char *chunks, const char *script)
{
    Reset(0);
    FixtureDma->GfxEngineWait = engine_wait;
    EmitScript = script;
    VsyncPulses = 1; /* The Ps4WddmDmaKickRetire of this fixture expects one. */
    for (ULONG fence = 10; *chunks; ++fence, ++chunks)
    {
        PS4_WDDM_PENDING_SLOT *slot = &Pending.Slots[FixtureDma->PendingTail % PS4_WDDM_PENDING_RING_SIZE];

        AddSlot(fence, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 0, TRUE);
        slot->StartOffset = 0;
        slot->EndOffset = (ULONG)(*chunks - '0') * 8;
    }
}

static void TestEngineWaitPump(void)
{
    const PS4_WDDM_PENDING_SLOT *slots = Pending.Slots;
    PS4_WDDM_ENGINE active;
    char script[PS4_WDDM_DPC_MAX_STEPS + 9];

    /* Without the switch, the second chunk waits for the first one. */
    StartWaitCase(FALSE, "2", "GS");
    Pump();
    Pump();
    CHECK(Emits == 1 && slots[0].NextOffset == 8);
    Gfx.Done = 1;
    Pump();
    CHECK(Emits == 2 && slots[0].Engine == Ps4WddmEngineSdma && slots[0].NextOffset == 16);

    /* With it, all chunks of all slots go out at once, in order. */
    StartWaitCase(TRUE, "411", "GS-GSG");
    Pump();
    CHECK(Emits == 6 && !*EmitScript && !NoticeCount && FixtureDma->PendingHead == 0);
    for (ULONG i = 0; i < 4; ++i)
        CHECK(EmitStarts[i] == i * 8);
    CHECK(slots[0].Engine == Ps4WddmEngineGfx && slots[0].HwFence == 2 && slots[0].NextOffset == 32);
    CHECK(slots[1].Engine == Ps4WddmEngineSdma && slots[1].HwFence == 2);
    CHECK(slots[2].Engine == Ps4WddmEngineGfx && slots[2].HwFence == 3);
    CHECK(Ps4WddmGetPipelineStateLocked(FixtureDma, &active));
    FixtureDma->GfxEngineWait = FALSE;
    CHECK(!Ps4WddmGetPipelineStateLocked(FixtureDma, &active));
    FixtureDma->GfxEngineWait = TRUE;
    /* The first chunk does not retire a slot, and no later slot overtakes it. */
    Gfx.Done = 1;
    Sdma.Done = 2;
    Pump();
    CHECK(!NoticeCount && FixtureDma->PendingHead == 0);
    Gfx.Done = 2;
    Pump();
    CheckNotice(0, 11, STATUS_SUCCESS);
    CHECK(FixtureDma->PendingHead == 2);
    Gfx.Done = 3;
    Pump();
    CheckNotice(1, 12, STATUS_SUCCESS);
    CHECK(FixtureDma->PendingHead == 3 && Emits == 6);

    /* Records without packets at the end keep the fence of the chunk before them. */
    StartWaitCase(TRUE, "2", "G-");
    Pump();
    CHECK(slots[0].Engine == Ps4WddmEngineGfx && slots[0].HwFence == 1 && slots[0].NextOffset == 16);
    CHECK(!NoticeCount);

    /* A busy ring stops the slot where it is, and nothing behind it goes out. */
    StartWaitCase(TRUE, "21", "GBSG");
    Pump();
    CHECK(Emits == 2 && slots[0].State == Ps4WddmSlotHwInFlight && slots[0].NextOffset == 8);
    CHECK(slots[1].State == Ps4WddmSlotQueuedHw && FixtureDma->TimerArmed);
    CHECK(!Ps4WddmGetPipelineStateLocked(FixtureDma, &active));
    Pump();
    CHECK(Emits == 4 && EmitStarts[2] == 8 && slots[0].HwFence == 1 && slots[0].Engine == Ps4WddmEngineSdma);

    /* If the chunk is done by then, the slot goes on behind it. */
    StartWaitCase(TRUE, "2", "GBS");
    Pump();
    Gfx.Done = 1;
    Pump();
    CHECK(Emits == 3 && EmitStarts[2] == 8 && !NoticeCount && slots[0].Engine == Ps4WddmEngineSdma);

    /* A bad record behind a good chunk faults the slot and never reaches SoftGPU. */
    StartWaitCase(TRUE, "21", "GX");
    Pump();
    CheckNotice(0, 10, STATUS_NOT_SUPPORTED);
    CHECK(Emits == 2 && !HandOffs && FixtureDma->FaultedFence == 10 && FixtureDma->PendingHead == 0);

    /* SoftGPU still waits for both engines. */
    StartWaitCase(TRUE, "2", "SG");
    AddSlot(11, Ps4WddmSlotQueuedSoftGpu, Ps4WddmEngineNone, 0, 8, FALSE);
    Pump();
    Sdma.Done = 1;
    Pump();
    CHECK(Emits == 2 && !HandOffs);
    Gfx.Done = 1;
    Pump();
    CHECK(HandOffs == 1);

    /* One DPC does a bounded number of steps and asks for another. */
    memset(script, 'G', sizeof(script) - 1);
    script[sizeof(script) - 1] = 0;
    StartWaitCase(TRUE, "1", script);
    Pending.Slots[0].EndOffset = (sizeof(script) - 1) * 8;
    Pump();
    CHECK(Emits == PS4_WDDM_DPC_MAX_STEPS && RetireKicks == 1);
    Pump();
    CHECK(Emits == sizeof(script) - 1 && RetireKicks == 1);
}

static void TestFaultAndResetGate(void)
{
    Reset(0);
    AddSlot(20, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 1, 16, TRUE);
    AddSlot(21, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 2, 8, TRUE);
    AddSlot(22, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 8, TRUE);
    AddSlot(23, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 8, TRUE);
    FixtureDma->FaultedFence = 24;
    FixtureDma->FaultStatus = STATUS_INSUFFICIENT_RESOURCES;
    Gfx.Done = 2;
    Device.Resetting = TRUE;
    Pump();
    CHECK(Attempts == 0 && FixtureDma->PendingHead == 0);

    Device.Resetting = FALSE;
    Pump();
    CheckNotice(0, 20, STATUS_SUCCESS);
    CheckNotice(1, 24, STATUS_INSUFFICIENT_RESOURCES);
    CHECK(NoticeCount == 2 && FixtureDma->PendingHead == 1 && Emits == 0 && HandOffs == 0 && Drains == 1);
    CHECK(Pending.Slots[1].State == Ps4WddmSlotHwInFlight && Pending.Flags[1]);
    Pump();
    CHECK(NoticeCount == 2 && Drains == 1);
}

static void TestGartQuarantineStopsQueuedWork(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .GartMdlInvalidationFailed = TRUE};

    Reset(0);
    FixtureDma->Gmc = &gmc;
    AddSlot(20, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 1, 16, TRUE);
    AddSlot(21, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 8, TRUE);
    Gfx.Done = 1;
    NotifySucceeds = FALSE;
    Pump();
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->FaultedFence == 0);
    CHECK(Emits == 0 && HandOffs == 0 && NoticeCount == 0);
    NotifySucceeds = TRUE;
    Pump();
    CheckNotice(0, 20, STATUS_SUCCESS);
    CheckNotice(1, 21, STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->PendingHead == 1 && FixtureDma->PendingTail == 2);
    CHECK(Emits == 0 && HandOffs == 0 && Pending.Slots[1].State == Ps4WddmSlotQueuedHw);

    Reset(0);
    FixtureDma->Gmc = &gmc;
    AddSlot(30, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 2, 8, TRUE);
    AddSlot(31, Ps4WddmSlotQueuedSoftGpu, Ps4WddmEngineNone, 0, 8, FALSE);
    Pump();
    CheckNotice(0, 30, STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 2);
    CHECK(Emits == 0 && HandOffs == 0 &&
          Pending.Slots[0].State == Ps4WddmSlotHwInFlight && Pending.Slots[0].HwFence == 2);

    Reset(0);
    FixtureDma->Gmc = &gmc;
    AddSlot(35, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 3, 8, TRUE);
    Gfx.Done = 3;
    Pump();
    CheckNotice(0, 35, STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->PendingHead == 0 && FixtureDma->PendingTail == 1 && Emits == 0);
    CHECK(Pending.Slots[0].State == Ps4WddmSlotQueuedHw && Pending.Slots[0].StartOffset == 8);
}

static void TestGartQuarantineAdmission(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE};
    KIRQL fence_irql, wddm_irql;
    Reset(0);
    FixtureDma->Gmc = &gmc;
    KeAcquireSpinLock(&Device.FenceLock, &fence_irql);
    KeAcquireSpinLock(&FixtureDma->Lock, &wddm_irql);
    CHECK(!Ps4WddmFailOnGartQuarantineLocked(FixtureDma, 40));
    gmc.GartMdlInvalidationFailed = TRUE;
    CHECK(Ps4WddmFailOnGartQuarantineLocked(FixtureDma, 40));
    CHECK(!Ps4WddmFailOnGartQuarantineLocked(FixtureDma, 41));
    KeReleaseSpinLock(&FixtureDma->Lock, wddm_irql);
    KeReleaseSpinLock(&Device.FenceLock, fence_irql);
    Pump();
    CheckNotice(0, 40, STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->FaultedFence == 40 && Emits == 0 && HandOffs == 0);
}

static void TestFaultWaitsForPriorCompletionNotification(void)
{
    Reset(0);
    AddSlot(50, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 1, 16, TRUE);
    Gfx.Done = 1;
    FixtureDma->FaultedFence = 51;
    FixtureDma->FaultStatus = STATUS_DEVICE_NOT_READY;
    NotifySucceeds = FALSE;
    Pump();
    CHECK(Attempts == 1 && NoticeCount == 0 && !FixtureDma->FaultReported);
    CHECK(FixtureDma->PendingHead == 0 && RetryMs == PS4_WDDM_PUMP_MS);
    NotifySucceeds = TRUE;
    Pump();
    CheckNotice(0, 50, STATUS_SUCCESS);
    CheckNotice(1, 51, STATUS_DEVICE_NOT_READY);
    CHECK(FixtureDma->PendingHead == 1 && FixtureDma->FaultReported);

    Reset(0);
    AddSlot(60, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 2, 16, TRUE);
    FixtureDma->FaultedFence = 61;
    FixtureDma->FaultStatus = STATUS_DEVICE_NOT_READY;
    Pump();
    CheckNotice(0, 61, STATUS_DEVICE_NOT_READY);
    Gfx.Done = 2;
    NotifySucceeds = FALSE;
    Pump();
    CHECK(FixtureDma->PendingHead == 0 && RetryMs == PS4_WDDM_PUMP_MS);
    NotifySucceeds = TRUE;
    Pump();
    CheckNotice(1, 60, STATUS_SUCCESS);
    CHECK(FixtureDma->PendingHead == 1 && NoticeCount == 2);
}

static void TestPartialEmitFault(void)
{
    Reset(0);
    AddSlot(30, Ps4WddmSlotHwInFlight, Ps4WddmEngineGfx, 5, 8, TRUE);
    AddSlot(31, Ps4WddmSlotQueuedHw, Ps4WddmEngineNone, 0, 8, TRUE);
    Pending.Slots[0].StartOffset = 0;
    Gfx.Done = 5;
    EmitStatus = STATUS_NOT_SUPPORTED;
    NotifySucceeds = FALSE;
    Pump();
    CHECK(Emits == 1 && Attempts == 1 && FixtureDma->FaultedFence == 30 && !FixtureDma->FaultReported);
    CHECK(FixtureDma->PendingHead == 0 && HandOffs == 0 && NoticeCount == 0 && RetryMs == PS4_WDDM_PUMP_MS);

    NotifySucceeds = TRUE;
    Pump();
    Pump();
    CheckNotice(0, 30, STATUS_NOT_SUPPORTED);
    CHECK(Emits == 1 && Attempts == 2 && HandOffs == 0 && FixtureDma->PendingHead == 0);
    CHECK(NoticeCount == 1 && Drains == 1 && FixtureDma->FaultReported);
}

static void TestPrivateSlotRetry(void)
{
    PS4_GFX3D_STATE state = { .Gfx = &Gfx, .NextSlot = 3, .SlotFence = {0, 0, 0, 17},
                              .SlotIsCompute = {FALSE, FALSE, FALSE, TRUE} };
    ULONG slot = 99;
    Gfx.Done = 16;
    CHECK(Ps4Gfx3dAcquireSlotLocked(&state, &slot) == STATUS_IO_TIMEOUT);
    CHECK(slot == 99 && state.NextSlot == 3 && state.SlotFence[3] == 17);
    Gfx.Done = 17;
    CHECK(Ps4Gfx3dAcquireSlotLocked(&state, &slot) == STATUS_SUCCESS);
    CHECK(slot == 3 && state.NextSlot == 0 && state.SlotFence[3] == 0);
}

static void TestVolumeBlitSpans(void)
{
    PS4_WDDM_3D_CMD cmd = {.SrcWidth = 79, .SrcHeight = 7, .SrcPitchBytes = 512,
        .DstWidth = 39, .DstHeight = 3, .DstPitchBytes = 256,
        .RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM, .CopyFormat = PS4_3D_FMT_R8G8B8A8_UNORM,
        .BltVolume = {5, 2, 1}};
    ULONGLONG src, dst;
    CHECK(Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
    CHECK(src == 17920 && dst == 768);
    cmd.BltVolume.DstSlice = 2;
    CHECK(!Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
    cmd.BltVolume.DstSlice = 0;
    cmd.SrcPitchBytes = 256;
    CHECK(!Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
    cmd.SrcPitchBytes = 512;
    cmd.CopyFormat = cmd.RtvFormat = PS4_3D_FMT_BC1_UNORM;
    CHECK(!Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));

    /* Slices of a native mip chain are eight rows apart, and small levels have 64-byte rows. */
    cmd.CopyFormat = cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    cmd.BltVolume.SrcDepth = 5 | PS4_3D_BLT_VOLUME_NATIVE;
    CHECK(Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
    CHECK(src == 512 * 8 * 5 && dst == 768);
    cmd.SrcWidth = 15;
    cmd.DstWidth = 7;
    cmd.SrcPitchBytes = cmd.DstPitchBytes = 64;
    CHECK(Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
    CHECK(src == 64 * 8 * 5 && dst == 64 * 3);
    cmd.BltVolume.SrcDepth = 5;
    CHECK(!Ps4Gfx3dVolumeBlitSpans(&cmd, &src, &dst));
}

static void TestVolumeMipLayout(void)
{
    PS4_3D_SRV_BINDING view = {.Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 129, .Height = 7, .DepthOrArray = 5,
        .PitchBytes = 768, .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D), .MipLevels = 3};
    ULONG descs[3 * 8] = {0};
    const ULONG *mip0 = descs, *mip1 = descs + 8, *mip2 = descs + 16;
    ULONGLONG span;

    CHECK(Ps4WddmVolumeSrvLayout(&view, 0x10000, descs, &span));
    CHECK(mip0[0] == 0x100 && mip0[4] == (191UL << 13 | 4UL));
    CHECK(mip1[0] == 0x169 && mip1[2] == (2UL << 14 | 63UL) && mip1[4] == (63UL << 13 | 1UL));
    CHECK(mip2[0] == 0x16f && mip2[2] == 31 && mip2[4] == (63UL << 13) && span == 0x7000);
    CHECK(!Ps4WddmVolumeSrvLayout(&view, 0x10001, NULL, &span));
    view.PitchBytes = 1024;
    CHECK(!Ps4WddmVolumeSrvLayout(&view, 0, NULL, &span));
    view.PitchBytes = 768;
    view.MipLevels = 13;
    CHECK(!Ps4WddmVolumeSrvLayout(&view, 0, NULL, &span));
}

static void TestMrtDraw(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_MRT, .Op = PS4_3D_OP_DRAW};
    PS4_3D_MRT_DRAW *mrt = &cmd.Mrt;
    PS4_3D_RTV_BINDING *rtv7 = &mrt->Rtvs[6];
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_WDDM_3D_MRT translated;
    BOOLEAN write, dsv;
    ULONG spi, shader_mask;

    mrt->Flags = PS4_3D_MRT_VOLUME_MIPS;
    mrt->ExportMask = mrt->Fp16Mask = 0x80;
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
    {
        mrt->Rtvs[i].Address = 0xabcdef;
        CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_MRT_PATCH_OFFSET(i), &write, &dsv) && write && !dsv);
        CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_MRT_PATCH_OFFSET(i) + 8, &write, &dsv));
    }
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress), &write, &dsv));
    Ps4Zero3dCmdAddresses(&cmd);
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
        CHECK(mrt->Rtvs[i].Address == 0);
    CHECK(PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd) && mrt->ExportMask == 0x80 && mrt->Fp16Mask == 0x80);

    cmd.Ps.CodeAddress = 0x10000;
    *rtv7 = (PS4_3D_RTV_BINDING){.Address = 0x13100, .Format = PS4_3D_FMT_R8G8B8A8_UNORM,
        .Width = 129, .Height = 5, .PitchBytes = 768, .ColorWriteMask = 6, .BlendEnable = 1};
    CHECK(Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    CHECK(addrs.Mrt == &translated && addrs.Rtv == 0 && translated.ExportMask == 0x80);
    CHECK(translated.Rtvs[6].Address == 0x23100 && translated.Rtvs[6].ColorWriteMask == 6);
    rtv7->Address += 0x100; /* A 3840-byte target would extend past the slab. */
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    rtv7->Address = 0;
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    rtv7->Address = 0x13100;
    rtv7->Width = 193;
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    rtv7->Width = 129;
    mrt->Fp16Mask = 0;
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));

    Ps4WddmMrtExportFormats(0x89, 0x80, 0, FALSE, &spi, &shader_mask);
    CHECK(spi == 0x499 && shader_mask == 0xf000f00f);
    Ps4WddmMrtExportFormats(0x80, 0, 0, FALSE, &spi, &shader_mask);
    CHECK(spi == 0x9 && shader_mask == 0xf0000000);
    Ps4WddmMrtExportFormats(0x89, 1, 0x80007000u, FALSE, &spi, &shader_mask);
    CHECK(spi == 0x874 && shader_mask == 0xf000f00f);

    cmd.RtvAddress = 0x10100;
    cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    cmd.RtvWidth = 8;
    cmd.RtvHeight = 4;
    cmd.RtvPitchBytes = 256;
    cmd.ColorWriteMask = 1;
    mrt->ExportMask = 0xff;
    mrt->Fp16Mask = 0x80;
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
    {
        mrt->Rtvs[i] = (PS4_3D_RTV_BINDING){.Address = 0x10900 + 0x800 * i,
            .Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 8, .Height = 4, .PitchBytes = 256,
            .ColorWriteMask = 1u << (i % 4), .BlendEnable = i == 6};
    }
    CHECK(Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    CHECK(addrs.Rtv == 0x20100 && translated.ExportMask == 0xff);
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
    {
        CHECK(translated.Rtvs[i].Address == 0x20900 + 0x800 * i);
        CHECK(translated.Rtvs[i].ColorWriteMask == (1u << (i % 4)));
    }
    Ps4WddmMrtExportFormats(translated.ExportMask, mrt->Fp16Mask, 0, FALSE, &spi, &shader_mask);
    CHECK(spi == 0x49999999 && shader_mask == 0xffffffff);
    cmd.Op = PS4_3D_OP_DISPATCH;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

/* Version 17 places the v5 color targets behind the v14 geometry stages. */
static void TestGeometryMrtRecord(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT |
                                      PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS,
                           .Op = PS4_3D_OP_DRAW};
    PS4_3D_MRT_DRAW *mrt = Ps4WddmMrtMutable(&cmd);
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_WDDM_3D_MRT translated;
    BOOLEAN write, dsv;

    CHECK(sizeof(cmd) == 4376 && (void *)&cmd.GsMrt.Geometry == (void *)&cmd.PointGs);
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd) &&
          PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd) && !PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, 1, 0) && Ps4WddmGeometryGsQualified(&cmd, 1, 1));
    CHECK(mrt == &cmd.GsMrt.Mrt && Ps4WddmMrt(&cmd) == mrt);
    CHECK(PS4_3D_GS_MRT_PATCH_OFFSET(6) + sizeof(PS4_3D_RTV_BINDING) <=
          FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs));
    mrt->ExportMask = 0x80;
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
    {
        mrt->Rtvs[i].Address = 0xabcdef;
        CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_GS_MRT_PATCH_OFFSET(i), &write, &dsv) && write && !dsv);
        CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_GS_MRT_PATCH_OFFSET(i) + 8, &write, &dsv));
        CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_MRT_PATCH_OFFSET(i), &write, &dsv) ||
              Ps4MrtPatchTarget(&cmd, PS4_3D_MRT_PATCH_OFFSET(i)) ||
              PS4_3D_MRT_PATCH_OFFSET(i) == PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET ||
              PS4_3D_MRT_PATCH_OFFSET(i) == PS4_3D_POINT_GS_RING_PATCH_OFFSET);
    }
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_POINT_GS_CODE_PATCH_OFFSET, &write, &dsv) && !write);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_POINT_GS_RING_PATCH_OFFSET, &write, &dsv) && write);
    cmd.PointGs.Gs.CodeAddress = cmd.PointGs.GsCopyVs.CodeAddress = cmd.PointGs.RingAddress = 1;
    Ps4Zero3dCmdAddresses(&cmd);
    for (UINT i = 0; i < RTL_NUMBER_OF(mrt->Rtvs); ++i)
        CHECK(mrt->Rtvs[i].Address == 0);
    CHECK(!cmd.PointGs.Gs.CodeAddress && !cmd.PointGs.GsCopyVs.CodeAddress && !cmd.PointGs.RingAddress);
    CHECK(mrt->ExportMask == 0x80);

    cmd.Ps.CodeAddress = 0x10000;
    mrt->Rtvs[6] = (PS4_3D_RTV_BINDING){.Address = 0x13100, .Format = PS4_3D_FMT_R8G8B8A8_UNORM,
        .Width = 129, .Height = 5, .PitchBytes = 768, .ColorWriteMask = 6};
    CHECK(Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    CHECK(addrs.Mrt == &translated && translated.ExportMask == 0x80 &&
          translated.Rtvs[6].Address == 0x23100 && translated.Rtvs[6].ColorWriteMask == 6);
    mrt->Flags = PS4_3D_MRT_VOLUME_MIPS;
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
}

static ULONG ReadPm4Register(const PS4_IB_BUILDER *Ib, ULONG Opcode, ULONG Register);

static void TestLayeredGeometryDraw(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT |
                                      PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS,
                           .Op = PS4_3D_OP_DRAW};
    PS4_3D_MRT_DRAW *mrt = Ps4WddmMrtMutable(&cmd);
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_WDDM_3D_MRT translated;
    ULONG words[64], cntl, format;
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    ULONGLONG span;

    /* Position exports: POS0, misc vector, clip/cull distances. */
    Ps4WddmPositionExports(0, FALSE, FALSE, FALSE, &cntl, &format);
    CHECK(cntl == 0 && format == 4);
    Ps4WddmPositionExports(0x0103, FALSE, FALSE, FALSE, &cntl, &format);
    CHECK(cntl == (0x0103 | (1u << 22)) && format == 0x44);
    Ps4WddmPositionExports(0x00ff, FALSE, FALSE, FALSE, &cntl, &format);
    CHECK(cntl == (0xff | (3u << 22)) && format == 0x444);
    Ps4WddmPositionExports(0x00ff, TRUE, TRUE, FALSE, &cntl, &format);
    CHECK(cntl == (0xff | (1u << 18) | (0xfu << 21)) && format == 0x4444);

    CHECK(Ps4WddmLayers(&cmd) == 1);
    cmd.PointGs.Layers = 6;
    CHECK(Ps4WddmLayers(&cmd) == 1); /* No layer output: only slice 0 is reachable. */
    cmd.PointGs.OutputFlags = PS4_3D_GS_WRITES_LAYER;
    CHECK(Ps4WddmLayers(&cmd) == 6);

    /* 64x64 RGBA8 slices, 256-byte pitch. */
    CHECK(Ps4WddmLayerBytes(256, 61, FALSE) == 256 * 61 && Ps4WddmLayerBytes(256, 61, TRUE) == 256 * 64);
    span = 0x4000;
    CHECK(Ps4WddmLayeredSpan(&cmd, 0x4000, &span) && span == 6 * 0x4000);
    span = 0x4000;
    CHECK(!Ps4WddmLayeredSpan(&cmd, 0x3f00, &span) && !Ps4WddmLayeredSpan(&cmd, 0x4080, &span) &&
          !Ps4WddmLayeredSpan(&cmd, 0, &span) && !Ps4WddmLayeredSpan(&cmd, 1ULL << 41, &span));
    cmd.PointGs.Layers = 1;
    CHECK(Ps4WddmLayeredSpan(&cmd, 0, &span) && span == 0x4000);
    cmd.PointGs.Layers = 6;

    /* The MRT translation covers all layers of a target, not only its first. */
    cmd.Ps.CodeAddress = 0x10000;
    mrt->ExportMask = 2;
    mrt->Rtvs[0] = (PS4_3D_RTV_BINDING){.Address = 0x10000, .Format = PS4_3D_FMT_R8G8B8A8_UNORM,
        .Width = 64, .Height = 16, .PitchBytes = 256, .ColorWriteMask = 15};
    cmd.PointGs.Layers = 5; /* One 4 KiB slice past the end of the fixture mapping. */
    CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    cmd.PointGs.Layers = 4;
    CHECK(Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &translated, NULL));
    cmd.PointGs.Layers = 6;

    addrs.Rtv = 0x100000;
    cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    cmd.RtvWidth = cmd.RtvHeight = 61;
    cmd.RtvPitchBytes = 256;
    cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT;
    cmd.DsvWidth = cmd.DsvHeight = 61;
    cmd.DsvPitchBytes = 256;
    CHECK(Ps4WddmEmitLayeredViews(&ib, &cmd, &addrs, TRUE) && !ib.Overflow);
    /* 61 exact rows: the slice register is the array stride, not a padded height. */
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x31A) == 60 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x31B) == 5u << 13 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x329) == 15 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x32A) == 5u << 13 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x02) == 5u << 13);

    /* A small level of a mip chain: 64-byte rows, and slices of 256 bytes and 64 pixels. */
    cmd.RtvWidth = 15;
    cmd.RtvHeight = 4;
    cmd.RtvPitchBytes = 64;
    ib.Pos = 0;
    CHECK(Ps4WddmEmitLayeredViews(&ib, &cmd, &addrs, FALSE) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x31A) == 0);
    cmd.RtvHeight = 3;
    CHECK(!Ps4WddmEmitLayeredViews(&ib, &cmd, &addrs, FALSE));
    cmd.RtvWidth = cmd.RtvHeight = 61;
    cmd.RtvPitchBytes = 256;
    CHECK(Ps4Gfx7LinearAligned(16, 4) && Ps4Gfx7LinearAligned(64, 1) && Ps4Gfx7LinearAligned(8, 16) &&
          !Ps4Gfx7LinearAligned(8, 4) && !Ps4Gfx7LinearAligned(4, 16));
    ib.Pos = 0;
    Ps4WddmEmitGsOutputState(&ib, &cmd, 0);
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x207) == ((1u << 18) | (1u << 21) | (1u << 24)) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x1C3) == 0x44);
    cmd.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    CHECK(!Ps4WddmEmitLayeredViews(&ib, &cmd, &addrs, TRUE));
    cmd.PointGs.Layers = 1;
    ib.Pos = 0;
    CHECK(Ps4WddmEmitLayeredViews(&ib, &cmd, &addrs, TRUE) && ib.Pos == 0);
    Ps4WddmEmitGsOutputState(&ib, &cmd, 0);
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x207) == ((1u << 21) | (1u << 24)));
}

static void TestViewportArrayDraw(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS |
                                      PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS,
                           .Op = PS4_3D_OP_DRAW};
    ULONG words[256], cntl, format;
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    const ULONG vport = 0x10F;

    _Static_assert(sizeof(cmd.ExtraViewports) <= sizeof(cmd.ExtendedVbs), "viewports grow the record");
    CHECK(!Ps4WddmUsesViewportArray(&cmd));
    cmd.PointGs.OutputFlags = PS4_3D_GS_WRITES_VIEWPORT;
    CHECK(Ps4WddmUsesViewportArray(&cmd) && Ps4WddmLayers(&cmd) == 1);
    Ps4WddmPositionExports(1, TRUE, FALSE, TRUE, &cntl, &format);
    CHECK(cntl == (1 | (1u << 19) | (1u << 21) | (1u << 22) | (1u << 24)) && format == 0x444);

    cmd.PointGs.Gs.CodeAddress = 0x1111;
    cmd.PointGs.GsCopyVs.CodeAddress = 0x2222;
    Ps4WddmSetGsScissor(&cmd, 1, 8, 16, 24, 32);
    Ps4WddmSetGsScissor(&cmd, 7, 1, 2, 3, 4);
    Ps4WddmSetGsScissor(&cmd, 8, 5, 6, 7, 8);
    Ps4WddmSetGsScissor(&cmd, 9, 640, 0, 700, 100);    /* Outside of the target. */
    Ps4WddmSetGsScissor(&cmd, 15, 100, 200, 32767, 32767);
    CHECK(cmd.PointGs.Gs.CodeAddress == 0x1111 && cmd.PointGs.GsCopyVs.CodeAddress == 0x2222 &&
          cmd.PointGs.Gs.GsScissors[14] == 0x20001 && cmd.PointGs.GsCopyVs.GsScissors[0] == 0x60005);
    cmd.ExtraViewports[0] = (PS4_3D_VIEWPORT){8.f, 16.f, 16.f, 32.f, 0.25f, 0.75f};
    cmd.ExtraViewports[14] = (PS4_3D_VIEWPORT){100.f, 200.f, 2.f, 4.f, 1.f, 0.f};

    Ps4WddmEmitViewportArray(&ib, &cmd, 640, 480);
    CHECK(!ib.Overflow);
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x90) == 1u << 31 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x91) == ((480u << 16) | 640));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x96) == ((1u << 31) | (16u << 16) | 8) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x97) == ((32u << 16) | 24));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x98) == 1u << 31 &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x99) == 0); /* Never set: empty. */
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xA2) == ((1u << 31) | (2u << 16) | 1) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xA5) == ((8u << 16) | 7) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xA7) == 0);
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xB2) == ((1u << 31) | (200u << 16) | 100) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xB3) == ((480u << 16) | 640));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xB6) == Ps4FloatToBits(0.25f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xB7) == Ps4FloatToBits(0.75f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xD2) == Ps4FloatToBits(0.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0xD3) == Ps4FloatToBits(1.f));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 6) == Ps4FloatToBits(8.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 7) == Ps4FloatToBits(16.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 8) == Ps4FloatToBits(-16.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 9) == Ps4FloatToBits(32.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 10) == Ps4FloatToBits(0.5f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 11) == Ps4FloatToBits(0.25f));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 91) == Ps4FloatToBits(101.f) &&
          ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, vport + 94) == Ps4FloatToBits(-1.f));
    CHECK(ReadPm4Register(&ib, PM4_SET_CONTEXT_REG, 0x2AD) == 1);
}

static void TestExtendedVertexBindings(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Magic = PS4_WDDM_3D_CMD_MAGIC,
        .Size = sizeof(cmd),
        .Version = PS4_WDDM_3D_CMD_VERSION,
        .Op = PS4_3D_OP_DRAW
    };
    const ULONG Slot = PS4_3D_MAX_WDDM_VBS - 1UL;
    const ULONG Patch = PS4_3D_VB_PATCH_OFFSET(Slot) +
                        FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address);
    BOOLEAN write, dsv;

    CHECK(!Ps4IsValid3dPatchSlot(&cmd, Patch, &write, &dsv));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    Ps4WddmVbMutable(&cmd, Slot)->ByteSize = 4096;
    Ps4WddmVbMutable(&cmd, Slot)->Stride = 32;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) &&
          Ps4WddmVbCount(&cmd) == PS4_3D_MAX_WDDM_VBS);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, Patch, &write, &dsv) && !write && !dsv);
    CHECK(Ps4WddmVb(&cmd, Slot)->ByteSize == 4096 &&
          Ps4WddmVb(&cmd, Slot)->Stride == 32);
    Ps4WddmVbMutable(&cmd, Slot)->Address = 0x10000;
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(Ps4WddmVb(&cmd, Slot)->Address == 0 &&
          Ps4WddmVb(&cmd, Slot)->ByteSize == 4096);

    {
        ULONG table[PS4_GFX3D_IB_SLOT_BYTES / sizeof(ULONG)];
        Ps4Gfx3dResetVsDrawTable(table + PS4_WDDM_3D_SLOT_VS_TBL_OFF);
        for (ULONG i = 0; i < RTL_NUMBER_OF(table); ++i)
            table[i] = 0xa5a5a5a5UL;
        table[PS4_WDDM_3D_SLOT_VS_TBL_OFF / sizeof(ULONG)] = 1;
        Ps4Gfx3dResetVsDrawTable(table + PS4_WDDM_3D_SLOT_VS_TBL_OFF);
        CHECK(!table[PS4_WDDM_3D_SLOT_VS_TBL_OFF / sizeof(ULONG)]);
        CHECK(table[PS4_WDDM_3D_SLOT_PS_UAV_OFF / sizeof(ULONG)] == 0xa5a5a5a5UL);
        CHECK(table[(PS4_3D_VS_SRV_TABLE_OFFSET + 32UL) / sizeof(ULONG)] == 0xa5a5a5a5UL);
        CHECK(table[PS4_WDDM_3D_SLOT_VOLUME_DATA_OFF / sizeof(ULONG)] == 0xa5a5a5a5UL);
        CHECK(!table[PS4_3D_VS_TBL_VB_EXT_OFFSET / sizeof(ULONG)]);
        CHECK(!table[PS4_3D_VS_TBL_VB_STRIDE_EXT_OFFSET / sizeof(ULONG)]);
    }
}

static void TestPixelUavDescriptors(void)
{
    const PS4_3D_SRV_BINDING raw = {.Format = PS4_3D_FMT_R32_UINT, .Width = 8, .Height = 1,
        .PitchBytes = 4, .ByteSize = 32, .Flags = PS4_3D_SRV_FLAG_BUFFER, .DepthOrArray = 1, .MipLevels = 1};
    const ULONGLONG mc = 0x100041000ULL;
    PS4_3D_SRV_BINDING uav = raw;
    ULONG desc[8];

    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    CHECK(desc[0] == 0x41000 && desc[1] == 1 && desc[2] == 32);
    CHECK(!Ps4WddmBuildPsUavDesc(mc + 1, &uav, desc));
    uav.Flags |= PS4_3D_PS_UAV_FLAG_STRUCTURED;
    uav.PitchBytes = 16;
    uav.Width = 2;
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    CHECK(desc[0] == 0x41000 && desc[1] == 0x100001 && desc[2] == 2);
    uav.PitchBytes = 4;
    uav.Width = 8;
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    CHECK(desc[1] == 0x40001 && desc[2] == 8); /* Not a raw descriptor even at stride 4. */
    uav.PitchBytes = 2052;
    uav.ByteSize = 2052 * uav.Width;
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    uav = raw;
    uav.Flags |= PS4_3D_SRV_FLAG_TYPED_BUFFER;
    uav.Format = PS4_3D_FMT_R32_SINT;
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    CHECK(desc[0] == 0x41000 && desc[1] == 0x40001 && desc[2] == 8);
    CHECK(((desc[3] >> 12) & 7) == CIK_IMG_NUM_FORMAT_SINT && desc[4] == 0);
    uav.Format = PS4_3D_FMT_R32_FLOAT;
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc) && ((desc[3] >> 12) & 7) == CIK_IMG_NUM_FORMAT_FLOAT);
    uav.Format = PS4_3D_FMT_R32G32_UINT;
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    uav.PitchBytes = 8;
    uav.Width = 4;
    CHECK(Ps4WddmBuildPsUavDesc(mc + 4, &uav, desc) && desc[1] == 0x80001 && desc[2] == 4);
    uav = raw;
    uav.ByteSize = 31;
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc));

    uav = (PS4_3D_SRV_BINDING){.Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 24, .Height = 12,
        .PitchBytes = 256, .ByteSize = 3 * 256 * 12, .DepthOrArray = 3, .MipLevels = 1,
        .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY)};
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc) && desc[0] == 0x1000410);
    CHECK((desc[2] & 0x3FFF) == 23 && ((desc[2] >> 14) & 0x3FFF) == 11);
    CHECK(desc[3] >> 28 == CIK_SQ_RSRC_IMG_2D_ARRAY && (desc[4] & 0x1FFF) == 2);
    CHECK(((desc[4] >> 13) & 0x3FFF) == 63 && ((desc[5] >> 13) & 0x1FFF) == 2);
    CHECK(!Ps4WddmBuildPsUavDesc(mc + 128, &uav, desc));
    uav.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc) && desc[3] >> 28 == CIK_SQ_RSRC_IMG_3D);
    uav.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D);
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc)); /* Three slices. */
    uav.DepthOrArray = 1;
    CHECK(Ps4WddmBuildPsUavDesc(mc, &uav, desc) && desc[3] >> 28 == CIK_SQ_RSRC_IMG_2D);
    uav.Format = PS4_3D_FMT_R32G32B32A32_FLOAT;
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc)); /* The rows are too short. */
    uav.Format = PS4_3D_FMT_BC1_UNORM;
    CHECK(!Ps4WddmBuildPsUavDesc(mc, &uav, desc));
    puts("PASS raw, structured, typed and texture pixel UAV descriptors");
}

static void TestSeparateVsSrvs(void)
{
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW, .Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS};
    const UINT vsSlot = PS4_3D_MAX_VS_SRVS - 1;
    PS4_3D_SRV_BINDING binding = {.Format = PS4_3D_FMT_R8G8B8A8_UNORM,
        .Width = 2, .Height = 3, .PitchBytes = 256, .ByteSize = 768, .DepthOrArray = 1, .MipLevels = 1};
    PS4_WDDM_3D_ADDRS addrs = {0};
    ULONGLONG psAddrs[PS4_3D_MAX_PS_SRVS], span;
    ULONG slot[PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF / sizeof(ULONG) + 1];
    ULONG *table = slot + PS4_3D_VS_SRV_TABLE_OFFSET / sizeof(ULONG);
    ULONG *dims = table + PS4_3D_VS_SRV_DIM_OFFSET / sizeof(ULONG);
    const UINT vsPatch = PS4_3D_VS_SRV_PATCH_OFFSET(vsSlot);
    BOOLEAN write, dsv;

    _Static_assert(sizeof(cmd) == 4376, "P43D DMA record size changed");
    _Static_assert(PS4_3D_VS_SRV_TABLE_OFFSET + PS4_3D_VS_SRV_TABLE_BYTES <=
                       PS4_3D_VS_TBL_VB_EXT_OFFSET &&
                   PS4_WDDM_3D_SLOT_VS_SRV_IB_OFF == PS4_WDDM_3D_SLOT_IB_OFF,
                   "Separate VS table overlaps the IB layout");
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS;
    cmd.Op = PS4_3D_OP_DISPATCH;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Op = PS4_3D_OP_DRAW;

    CHECK((vsPatch & 7) == 0 && Ps4IsValid3dPatchSlot(&cmd, vsPatch, &write, &dsv) && !write && !dsv);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, vsPatch + 8, &write, &dsv));
    CHECK(Ps4SeparateSrvPatchTarget(&cmd, vsPatch) == &cmd.VsSrvs[vsSlot]);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(Ps4SeparateSrvPatchTarget(&cmd, vsPatch) == NULL);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_VS_SRVS;
    for (UINT i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
    {
        cmd.PsSrvs[i] = binding;
        cmd.PsSrvs[i].Address = 0x10000 + 0x100 * i;
    }
    cmd.VsSrvs[vsSlot] = binding;
    cmd.VsSrvs[vsSlot].Address = 0x11800;
    CHECK(Ps4WddmSeparateSrvSpan(&cmd.VsSrvs[vsSlot], &span) && span == 768);
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(cmd.PsSrvs[0].Address == 0 && cmd.VsSrvs[vsSlot].Address == 0 && cmd.VsSrvs[vsSlot].Width == 2);
    for (UINT i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        cmd.PsSrvs[i].Address = 0x10000 + 0x100 * i;
    cmd.VsSrvs[vsSlot].Address = 0x11800;
    CHECK(Ps4WddmTranslateSeparateSrvs(FixtureDma, cmd.PsSrvs, PS4_3D_MAX_PS_SRVS, psAddrs));
    CHECK(Ps4WddmTranslateSeparateSrvs(FixtureDma, cmd.VsSrvs, PS4_3D_MAX_VS_SRVS, addrs.VsSrvs));
    for (UINT i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        CHECK(psAddrs[i] == 0x20000 + 0x100 * i && psAddrs[i] != addrs.VsSrvs[vsSlot]);
    CHECK(addrs.VsSrvs[vsSlot] == 0x21800);
    memset(slot, 0xa5, sizeof(slot));
    Ps4WddmBuildVsSrvTable(&cmd, &addrs, table);
    CHECK(table[-1] == 0xa5a5a5a5 && table[PS4_3D_VS_SRV_TABLE_BYTES / sizeof(ULONG)] == 0xa5a5a5a5 &&
          slot[RTL_NUMBER_OF(slot) - 1] == 0xa5a5a5a5);
    CHECK(table[0] == 0 && dims[0] == 0);
    CHECK(table[8 * vsSlot] == (0x21800 >> 8) && dims[4 * vsSlot] == 2 &&
          dims[4 * vsSlot + 1] == 3 && dims[4 * vsSlot + 2] == 1 && dims[4 * vsSlot + 3] == 1);

    cmd.VsSrvs[vsSlot].Address++;
    CHECK(!Ps4WddmTranslateSeparateSrvs(FixtureDma, cmd.VsSrvs, PS4_3D_MAX_VS_SRVS, addrs.VsSrvs));
    cmd.VsSrvs[vsSlot].Address = 0x13e00;
    CHECK(!Ps4WddmTranslateSeparateSrvs(FixtureDma, cmd.VsSrvs, PS4_3D_MAX_VS_SRVS, addrs.VsSrvs));
    cmd.VsSrvs[vsSlot].Address = 0x11800;
    cmd.VsSrvs[vsSlot].ByteSize--;
    CHECK(!Ps4WddmSeparateSrvSpan(&cmd.VsSrvs[vsSlot], &span));
    cmd.VsSrvs[vsSlot].ByteSize++;
    cmd.VsSrvs[vsSlot].MipLevels = 2;
    CHECK(!Ps4WddmSeparateSrvSpan(&cmd.VsSrvs[vsSlot], &span));
    puts("PASS P43D v7: 8 distinct PS SRVs plus a ninth VS SRV");
}

/* The offsets are those of the shader test in gcn2-semantics-test.c, plus the
 * table pointer of the stage. */
static ULONG ExtSrvOffset(ULONG stage, ULONG slot, BOOLEAN dims)
{
    static const ULONG tables[] = {0x4400, 0x300, 0, 0xb00, 0x7b00, 0x7300};
    static const ULONG blocks[] = {0x1a00, 0x1700, 0x1a00, 0x2400, 0x2700, 0x1a00};
    ULONG base = tables[stage] + (stage == PS4_3D_EXT_STAGE_VS || stage == PS4_3D_EXT_STAGE_DS ? 0x300 : 0);

    if (slot >= 16)
        return tables[stage] + blocks[stage] + (dims ? 0xe00 + (slot - 16) * 16 : (slot - 16) * 32);
    return base + (slot >= 8 ? (dims ? 0x460 + (slot - 8) * 16 : 0x360 + (slot - 8) * 32) :
                               (dims ? 0x180 + slot * 16 : 0x40 + slot * 32));
}

static PS4_3D_EXT_SECTION *AppendExtSection(PS4_WDDM_3D_CMD *cmd, ULONG stage, ULONG first, ULONG count)
{
    PS4_3D_EXT_HEADER *header = (PS4_3D_EXT_HEADER *)(cmd + 1);
    PS4_3D_EXT_SECTION *section;
    ULONG i;

    if (cmd->Size == sizeof(*cmd))
    {
        header->Magic = PS4_3D_EXT_MAGIC;
        header->SectionCount = 0;
        cmd->Size += sizeof(*header);
    }
    section = (PS4_3D_EXT_SECTION *)((PUCHAR)cmd + cmd->Size);
    section->Stage = stage;
    section->FirstSlot = first;
    section->Count = count;
    section->Reserved = 0;
    header->SectionCount++;
    cmd->Size += sizeof(*section) + count * sizeof(PS4_3D_SRV_BINDING);
    for (i = 0; i < count; ++i)
    {
        PS4_3D_SRV_BINDING *srv = (PS4_3D_SRV_BINDING *)(section + 1) + i;
        memset(srv, 0, sizeof(*srv));
        srv->Address = 0x10000 + 256 * ((first + i) % 32);
        srv->Format = PS4_3D_FMT_R8G8B8A8_UNORM;
        srv->Width = first + i + 1;
        srv->Height = 2;
        srv->PitchBytes = 512;
        srv->ByteSize = 1024;
        srv->DepthOrArray = srv->MipLevels = 1;
    }
    return section;
}

static void TestExtendedSrvTables(void)
{
    enum { SlotBytes = PS4_3D_TESS_TBL_END };
    static const struct { ULONG Stage, First, Count; } sections[] = {
        {PS4_3D_EXT_STAGE_VS, 0, 1}, {PS4_3D_EXT_STAGE_VS, 15, 2}, {PS4_3D_EXT_STAGE_VS, 127, 1},
        {PS4_3D_EXT_STAGE_PS, 16, 112}, {PS4_3D_EXT_STAGE_GS, 7, 2}, {PS4_3D_EXT_STAGE_GS, 127, 1},
        {PS4_3D_EXT_STAGE_HS, 8, 9}, {PS4_3D_EXT_STAGE_DS, 0, 1}, {PS4_3D_EXT_STAGE_DS, 126, 2}};
    static ULONGLONG record[8192 + 1024], slot[SlotBytes / sizeof(ULONGLONG)];
    static UCHAR written[SlotBytes];
    PS4_WDDM_3D_CMD *cmd = (PS4_WDDM_3D_CMD *)record;
    PS4_3D_SRV_BINDING srv, *first;
    const ULONG *words = (const ULONG *)slot;
    PS4_3D_EXT_SECTION *section = NULL;
    BOOLEAN write, dsv;
    ULONGLONG span;
    ULONG i, j;

    _Static_assert(PS4_3D_SRV_EXT_END == 0x7300 && PS4_3D_TESS_TBL_END == 0xb700, "Draw slot layout");
    _Static_assert(PS4_3D_TESS_HS_VOLUMES == 0x8100 && PS4_3D_TESS_VOLUME_END == 0xc300, "Tessellation volumes");
    cmd->Op = PS4_3D_OP_DRAW;
    cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    cmd->Size = sizeof(*cmd);
    for (i = 0; i < RTL_NUMBER_OF(sections); ++i)
    {
        section = AppendExtSection(cmd, sections[i].Stage, sections[i].First, sections[i].Count);
        first = (PS4_3D_SRV_BINDING *)(section + 1);
        CHECK(Ps4IsValid3dPatchSlot(cmd, (ULONG)((PUCHAR)&first->Address - (PUCHAR)cmd), &write, &dsv) &&
              !write && !dsv);
        CHECK(!Ps4IsValid3dPatchSlot(cmd, (ULONG)((PUCHAR)&first->Format - (PUCHAR)cmd), &write, &dsv));
        CHECK(!Ps4IsValid3dPatchSlot(cmd, (ULONG)((PUCHAR)section - (PUCHAR)cmd), &write, &dsv));
    }
    CHECK(Ps4WddmRecordSize(cmd, sizeof(record)) == cmd->Size);

    memset(slot, 0xa5, sizeof(slot));
    CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_SUCCESS);
    memset(written, 0, sizeof(written));
    for (i = 0; i < RTL_NUMBER_OF(sections); ++i)
        for (j = sections[i].First; j < sections[i].First + sections[i].Count; ++j)
        {
            ULONG desc = ExtSrvOffset(sections[i].Stage, j, FALSE);
            ULONG dims = ExtSrvOffset(sections[i].Stage, j, TRUE);
            CHECK(words[desc / 4] == (0x20000 + 256 * (j % 32)) >> 8 && (words[desc / 4 + 2] & 0x3fff) == j);
            CHECK(words[dims / 4] == j + 1 && words[dims / 4 + 1] == 2 &&
                  words[dims / 4 + 2] == 1 && words[dims / 4 + 3] == 1);
            memset(written + desc, 1, 32);
            memset(written + dims, 1, 16);
        }
    /* Unbound slots of the stages read null descriptors; nothing else changes. */
    for (i = 0; i < SlotBytes; ++i)
        if (!written[i])
        {
            BOOLEAN cleared = (i >= 0x1a00 && i < 0x4400) || (i >= 0x4700 && i < 0x5b00) ||
                              (i >= 0x5e00 && i < 0x7300) || i >= 0x8d00;
            CHECK(((PUCHAR)slot)[i] == (cleared ? 0 : 0xa5));
        }

    /* A null view leaves its slot unbound, and an address outside of the
     * translated allocation fails the draw. */
    first = (PS4_3D_SRV_BINDING *)(section + 1);
    first->Address = 0;
    CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_SUCCESS &&
          words[ExtSrvOffset(PS4_3D_EXT_STAGE_DS, 126, FALSE) / 4] == 0);
    first->Address = 0x13d00;
    CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_INVALID_ADDRESS);
    first->Address = 0x10010;
    CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_INVALID_PARAMETER);
    Ps4Zero3dCmdAddresses(cmd);
    for (section = (PS4_3D_EXT_SECTION *)Ps4WddmFirstExtSection(cmd); section;
         section = (PS4_3D_EXT_SECTION *)Ps4WddmNextExtSection(cmd, section))
        for (i = 0; i < section->Count; ++i)
            CHECK(((PS4_3D_SRV_BINDING *)(section + 1))[i].Address == 0 &&
                  ((PS4_3D_SRV_BINDING *)(section + 1))[i].Height == 2);

    /* The scratch ring takes no table slot here, and its address must be valid and aligned. */
    {
        PS4_GFX3D_STATE gfx3d = {0}, *old_gfx3d = FixtureDma->Gfx3d;
        PS4_WDDM_3D_ADDRS addrs = {0};

        cmd->Size = sizeof(*cmd);
        CHECK(Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs) && !addrs.Scratch);
        section = AppendExtSection(cmd, PS4_3D_EXT_STAGE_SCRATCH, 0, 1);
        first = (PS4_3D_SRV_BINDING *)(section + 1);
        first->Flags = PS4_3D_SRV_FLAG_BUFFER;
        CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_SUCCESS);
        CHECK(Ps4IsValid3dPatchSlot(cmd, (ULONG)((PUCHAR)&first->Address - (PUCHAR)cmd), &write, &dsv) &&
              write && !dsv);
        FixtureDma->Gfx3d = &gfx3d;
        CHECK(!Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs));
        gfx3d.ShaderScratchEnabled = TRUE;
        CHECK(Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs) && addrs.Scratch == 0x20000);
        first->Address += 128;
        CHECK(!Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs));
        first->Address = 0x13d00;
        CHECK(!Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs));
        first->Address = 0;
        CHECK(!Ps4WddmTranslateScratch(FixtureDma, cmd, &addrs));
        FixtureDma->Gfx3d = old_gfx3d;
    }

    /* A dispatch fills the block behind the CS table. */
    cmd->Op = PS4_3D_OP_DISPATCH;
    cmd->Size = sizeof(*cmd);
    section = AppendExtSection(cmd, PS4_3D_EXT_STAGE_CS, 16, 1);
    first = (PS4_3D_SRV_BINDING *)(section + 1);
    first->Flags = PS4_3D_SRV_FLAG_BUFFER;
    first->PitchBytes = 12;
    CHECK(Ps4WddmBuildExtSrvTables(FixtureDma, cmd, slot) == STATUS_SUCCESS);
    CHECK(words[0x1a00 / 4] == 0x21000 && words[0x1a00 / 4 + 2] == 1024 &&
          words[0x2800 / 4] == 17 && words[0x2800 / 4 + 1] == 1 && words[0x2800 / 4 + 3] == 12);

    /* The span comes from the descriptor that the hardware will use. */
    srv = (PS4_3D_SRV_BINDING){.Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 100, .Height = 10,
                               .PitchBytes = 512, .DepthOrArray = 1, .MipLevels = 1};
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 5120);
    srv.ByteSize = 16;
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 5120);
    srv.PitchBytes = 396; /* The descriptor would use the width as its pitch. */
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.PitchBytes = 402;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.PitchBytes = 0;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.PitchBytes = 0xffffff00;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.PitchBytes = 512;
    srv.Flags = PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 512 * 16);
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_CUBE);
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.DepthOrArray = 12;
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 512 * 10 * 12);
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 512 * 10 * 12);
    srv.Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
    srv.DepthOrArray = 2049;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.DepthOrArray = 12;
    srv.Flags = 1UL << 31;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.Flags = 0;
    srv.Width = 16385;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.Width = 0;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.Width = 1;
    srv.Format = 0xffff;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    srv.Format = PS4_3D_FMT_BC1_UNORM;
    srv.Width = 200;
    CHECK(Ps4Gfx3dExtSrvSpan(cmd, &srv, &span) && span == 512 * 3 * 12);
    srv.Flags = PS4_3D_SRV_FLAG_BUFFER;
    srv.ByteSize = 0;
    CHECK(!Ps4Gfx3dExtSrvSpan(cmd, &srv, &span));
    puts("PASS P43D extension: SRV slots 0, 15, 16 and 127 of each stage, null views and strict spans");
}

static void TestSeparateVsSrvsProbe(void)
{
    static ULONG gtt[PS4_GFX3D_RING_SLOTS * PS4_GFX3D_IB_SLOT_BYTES / sizeof(ULONG)];
    const ULONG corruptAt[] = {0, 10, 0};
    const ULONG timeoutAt[] = {0, 0, 2};
    const NTSTATUS expected[] = {STATUS_SUCCESS, STATUS_DATA_ERROR, STATUS_IO_TIMEOUT};

    for (UINT i = 0; i < RTL_NUMBER_OF(expected); ++i)
    {
        const ULONG expectedDraws = timeoutAt[i] ? timeoutAt[i]
            : corruptAt[i] ? corruptAt[i] : 10UL;
        PS4_GFX3D_STATE state = {.Initialized = TRUE, .Gfx = &Gfx,
            .IbBo = {.CpuVa = (PUCHAR)gtt, .GpuMcAddr = 0x10000}};
        SrvProbe = &state;
        SrvProbeDraws = 0;
        SrvProbeCorruptAt = corruptAt[i];
        SrvProbeTimeOutAt = timeoutAt[i];
        CHECK(Ps4Gfx3dProbeSeparateVsSrvs(&state) == expected[i]);
        CHECK(SrvProbeDraws == expectedDraws);
        CHECK(state.SlotFence[0] == SrvProbeDraws && state.SlotFence[1] == SrvProbeDraws &&
              !state.SlotIsCompute[0] && !state.SlotIsCompute[1] && state.Lock == 0);
    }
    SrvProbe = NULL;
    puts("PASS private VS SRV probe: all 10 bindings, full readback failure, both slots retained on timeout");
}

static void TestLargeBlt(void)
{
    const ULONG format = PS4_3D_FMT_R8G8B8A8_UNORM;
    const ULONGLONG address = 0x12000;
    PS4_WDDM_3D_CMD cmd = {
        .Op = PS4_3D_OP_BLT_CONVERT,
        .SrcWidth = 16384,
        .SrcHeight = 16,
        .SrcPitchBytes = 16384 * 4,
    };

    CHECK(Ps4WddmValidBltExtent(&cmd, format, address, 8192, 8));
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address + 1, 8192, 8));
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address, 8192, 16385));
    cmd.SrcPitchBytes += 4;
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address, 8192, 8));
    cmd.SrcPitchBytes -= 5;
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address, 8192, 8));

    cmd.SrcWidth = 16;
    cmd.SrcHeight = 16384;
    cmd.SrcPitchBytes = 64;
    CHECK(Ps4WddmValidBltExtent(&cmd, format, address, 8, 8192));
    cmd.SrcPitchBytes = 60;
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address, 8, 8192));
    cmd.SrcPitchBytes = 64;
    cmd.Op = PS4_3D_OP_BLT_VOLUME_SLICE;
    CHECK(!Ps4WddmValidBltExtent(&cmd, format, address, 8, 8192));
    cmd.SrcHeight = 8192;
    CHECK(Ps4WddmValidBltExtent(&cmd, format, address, 8, 4096));
}

static void TestLargeRenderTargets(void)
{
    const ULONG format = PS4_3D_FMT_R8G8B8A8_UNORM;
    const ULONG limit = 16384;
    ULONG pitch, slice;
    ULONGLONG span;

    CHECK(Ps4WddmSurfaceTiles(limit, limit, limit * 4, 4, TRUE, &pitch, &slice));
    CHECK(pitch == 0x7ff && slice == 0x3fffff);
    CHECK(Ps4WddmSurfaceTiles(64, 9, 256, 4, TRUE, &pitch, &slice));
    CHECK(pitch == 7 && slice == 15);
    CHECK(Ps4WddmSurfaceTiles(64, 9, 256, 4, FALSE, &pitch, &slice));
    CHECK(pitch == 7 && slice == 8);
    CHECK(!Ps4WddmSurfaceTiles(limit, 8, (limit - 8) * 4, 4, TRUE, &pitch, &slice));
    CHECK(!Ps4WddmSurfaceTiles(8, 8, 33, 4, TRUE, &pitch, &slice));
    CHECK(Ps4Gfx3dMrtColorSpan(format, limit, 8, limit * 4, &span) && span == 524288);
    CHECK(Ps4Gfx3dMrtColorSpan(format, 8, limit, 256, &span) && span == 4194304);
    CHECK(Ps4Gfx3dMrtColorSpan(format, limit, limit, limit * 4, &span) && span == 1073741824);
    CHECK(!Ps4Gfx3dMrtColorSpan(format, limit + 1, 8, limit * 4, &span));
    CHECK(!Ps4Gfx3dMrtColorSpan(format, 8, limit + 1, 256, &span));
    CHECK(!Ps4Gfx3dMrtColorSpan(format, 8, 8, (limit + 8) * 4, &span));
}

static void TestCsCounterBindings(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS, .Op = PS4_3D_OP_DISPATCH};
    PS4_WDDM_3D_ADDRS addrs = {0};
    BOOLEAN write, dsv;

    _Static_assert(sizeof(cmd) == 4376, "P43D DMA record size changed");
    cmd.CsCounters.Flags = PS4_3D_CS_COUNTER_VOLUME_MIPS;
    cmd.CsCounters.Mask = 0xff;
    for (UINT i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        UINT offset = PS4_3D_CS_COUNTER_PATCH_OFFSET(i);
        CHECK((offset & 7) == 0 && Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && write && !dsv);
        CHECK(!Ps4IsValid3dPatchSlot(&cmd, offset + 4, &write, &dsv));
        cmd.CsCounters.Addresses[i] = 0x13100 + 4 * i;
    }
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress), &write, &dsv));
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    CHECK(cmd.CsCounters.Mask == 0xff);
    for (UINT i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
    {
        CHECK(cmd.CsCounters.Addresses[i] == 0);
        cmd.CsCounters.Addresses[i] = 0x13100 + 4 * i;
        cmd.CsUavs[i].Flags = PS4_3D_SRV_FLAG_BUFFER;
        addrs.CsUavs[i] = 0x20000 + 0x100 * i;
    }
    cmd.CsCounters.Addresses[7] = 0x13ffc; /* Exactly the final DWORD of the slab. */
    CHECK(Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    for (UINT i = 0; i < PS4_3D_MAX_CS_UAVS; ++i)
        CHECK(addrs.CsCounters[i] == cmd.CsCounters.Addresses[i] + 0x10000);
    cmd.CsCounters.Addresses[7] = 0x14000;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Addresses[7] = 0x13ff9;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Addresses[7] = 0;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Mask = 0x7f;
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_CS_COUNTER_PATCH_OFFSET(7), &write, &dsv));
    CHECK(Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Addresses[7] = 0x13ffc;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Addresses[7] = 0;
    cmd.CsUavs[0].Flags |= PS4_3D_SRV_FLAG_TYPED_BUFFER;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsUavs[0].Flags = PS4_3D_SRV_FLAG_BUFFER;
    addrs.CsUavs[0] = 0;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    addrs.CsUavs[0] = 0x20000;
    cmd.CsCounters.Mask |= 0x100;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.CsCounters.Mask = 0x7f;
    cmd.CsCounters.Flags |= 2;
    CHECK(!Ps4WddmTranslateCsCounters(FixtureDma, &cmd, &addrs));
    cmd.Op = PS4_3D_OP_DRAW;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && !PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS;
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_CS_COUNTER_PATCH_OFFSET(0), &write, &dsv));
}

static void TestNoSamplesDraw(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES,
        .Op = PS4_3D_OP_DRAW,
    };
    BOOLEAN write, dsv;
    UINT rtv1 = PS4_3D_MRT_PATCH_OFFSET(0);

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && !PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, rtv1, &write, &dsv));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    cmd.Op = PS4_3D_OP_DISPATCH;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && !PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES;
    cmd.Mrt.Flags = PS4_3D_MRT_VOLUME_MIPS;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, rtv1, &write, &dsv) && write && !dsv);
}

static void TestTwoSidedStencil(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL |
                   PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES,
        .FrontStencil = {PS4_3D_CMP_LESS_EQUAL, PS4_3D_STENCIL_OP_KEEP,
                         PS4_3D_STENCIL_OP_INVERT, PS4_3D_STENCIL_OP_REPLACE},
        .BackStencil = {PS4_3D_CMP_EQUAL, PS4_3D_STENCIL_OP_ZERO,
                        PS4_3D_STENCIL_OP_DECR, PS4_3D_STENCIL_OP_INCR_SAT},
    };
    ULONG depth = 0x16, stencil;

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    CHECK(Ps4WddmValidStencilFace(&cmd.FrontStencil) && Ps4WddmValidStencilFace(&cmd.BackStencil));
    Ps4WddmBuildStencilState(&cmd, TRUE, &depth, &stencil);
    CHECK(depth == 0x00200397 && stencil == 0x00951730);

    cmd.BackStencil.PassOp = 9;
    CHECK(!Ps4WddmValidStencilFace(&cmd.BackStencil));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS;
    depth = 0x16;
    Ps4WddmBuildStencilState(&cmd, FALSE, &depth, &stencil);
    CHECK(depth == 0x00300317 && stencil == 0x00730730);

    cmd.Op = PS4_3D_OP_CLEAR_RTV;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

static void TestIndexCut(void)
{
    static const ULONG packet16[] = {0xc0016900, 0x103, 0xffff, 0xc0016900, 0x2a5, 1};
    static const ULONG packet32[] = {0xc0016900, 0x103, 0xffffffff, 0xc0016900, 0x2a5, 1};
    ULONG words[RTL_NUMBER_OF(packet16)];
    PS4_IB_BUILDER ib = {words, 0, RTL_NUMBER_OF(words), FALSE};

    Ps4WddmEmitIndexCut(&ib, TRUE, PS4_3D_DRAW_INDEXED);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(words) && !memcmp(words, packet16, sizeof(words)));
    ib.Pos = 0;
    Ps4WddmEmitIndexCut(&ib, TRUE, PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDEX_32BIT | PS4_3D_DRAW_INDIRECT);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(words) && !memcmp(words, packet32, sizeof(words)));
    ib.Pos = 0;
    Ps4WddmEmitIndexCut(&ib, FALSE, PS4_3D_DRAW_INDEXED);
    Ps4WddmEmitIndexCut(&ib, TRUE, 0);
    CHECK(!ib.Overflow && ib.Pos == 0);
}

static void TestWideInterpolation(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP |
                   PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID,
    };
    ULONG words[48];
    PS4_IB_BUILDER ib = {words, 0, RTL_NUMBER_OF(words), FALSE};
    cmd.Vs.ParamCount = cmd.Ps.ParamCount = 32;
    cmd.Ps.PsInputCntl[15] = 8;
    cmd.Vs.PsInputCntlUpper[0] = 24;
    cmd.Vs.PsInputCntlUpper[15] = 0x41f;

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(Ps4WddmValidInterpolation(&cmd, TRUE, TRUE));
    CHECK(!Ps4WddmValidInterpolation(&cmd, FALSE, TRUE));
    CHECK(!Ps4WddmValidInterpolation(&cmd, TRUE, FALSE));
    Ps4WddmEmitPixelInterpolation(&ib, &cmd, TRUE);
    CHECK(!ib.Overflow && ib.Pos == 45);
    CHECK(words[7] == 62 && words[10] == 32);
    CHECK(words[11] == 0xc0206900 && words[12] == 0x191);
    CHECK(words[28] == 8 && words[29] == 24 && words[44] == 0x41f);

    cmd.Ps.ParamCount = 33;
    CHECK(!Ps4WddmValidInterpolation(&cmd, TRUE, TRUE));
    cmd.Ps.ParamCount = 1;
    cmd.Vs.ParamCount = 33;
    CHECK(!Ps4WddmValidInterpolation(&cmd, TRUE, TRUE));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_MRT;
    cmd.Vs.ParamCount = 2;
    cmd.Ps.PsInputCntl[0] = 1;
    ib.Pos = 0;
    Ps4WddmEmitPixelInterpolation(&ib, &cmd, TRUE);
    CHECK(!ib.Overflow && ib.Pos == 14 && words[7] == 2 && words[10] == 1 && words[13] == 1);
    cmd.Op = PS4_3D_OP_BO_PROG_DRAW;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

static void TestEarlyDepthStencil(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL,
        .Op = PS4_3D_OP_DRAW,
    };
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, TRUE, FALSE, FALSE, 0) == 0x1010);
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, TRUE, FALSE, FALSE, PS4_3D_DRAW_PS_KILL_ENABLE) == 0x1050);
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, FALSE, FALSE, FALSE, PS4_3D_DRAW_PS_KILL_ENABLE) == 0x50);
    CHECK(Ps4WddmDrawDbShaderControl(TRUE, FALSE, FALSE, FALSE, PS4_3D_DRAW_PS_KILL_ENABLE) == 0x41);
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, FALSE, TRUE, FALSE, PS4_3D_DRAW_PS_KILL_ENABLE) == 0x450);
    /* Memory writes: also behind a failed late test, but not behind a failed early one. */
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, FALSE, FALSE, TRUE, 0) == 0x600);
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, FALSE, TRUE, TRUE, PS4_3D_DRAW_PS_KILL_ENABLE) == 0x640);
    CHECK(Ps4WddmDrawDbShaderControl(TRUE, FALSE, FALSE, TRUE, 0) == 0x601);
    CHECK(Ps4WddmDrawDbShaderControl(FALSE, TRUE, FALSE, TRUE, 0) == 0x1410);
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && !PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES |
                  PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    cmd.Op = PS4_3D_OP_BO_PROG_DRAW;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

static void TestIntegerRenderTargetFormats(void)
{
    static const struct { ULONG format, cb, type, bpp, packed; } cases[] = {
        {PS4_3D_FMT_R32_UINT, 4, 4, 4, 0},
        {PS4_3D_FMT_R32_SINT, 4, 5, 4, 0},
        {PS4_3D_FMT_R32G32_UINT, 11, 4, 8, 0},
        {PS4_3D_FMT_R32G32_SINT, 11, 5, 8, 0},
        {PS4_3D_FMT_R32G32B32A32_UINT, 14, 4, 16, 0},
        {PS4_3D_FMT_R32G32B32A32_SINT, 14, 5, 16, 0},
        {PS4_3D_FMT_R8_UINT, 1, 4, 1, 7},
        {PS4_3D_FMT_R8G8_SINT, 3, 5, 2, 8},
        {PS4_3D_FMT_R8G8B8A8_UINT, 10, 4, 4, 7},
        {PS4_3D_FMT_R16_SINT, 2, 5, 2, 8},
        {PS4_3D_FMT_R16G16_UINT, 5, 4, 4, 7},
        {PS4_3D_FMT_R16G16B16A16_SINT, 12, 5, 8, 8},
        {PS4_3D_FMT_R10G10B10A2_UINT, 9, 4, 4, 7},
    };
    unsigned i;
    for (i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        PS4_WDDM_CB_FMT cb;
        ULONGLONG span;
        CHECK(Ps4WddmMapCbFormat(cases[i].format, &cb));
        CHECK(cb.CbFormat == cases[i].cb && cb.NumberType == cases[i].type &&
              cb.Bpp == cases[i].bpp && cb.CompSwap == 0 && cb.BlendBypass && !cb.BlendClamp);
        CHECK(Ps4WddmNarrowIntegerExport(cases[i].format) == cases[i].packed);
        CHECK(Ps4Gfx3dMrtColorSpan(cases[i].format, 64, 8, 64 * cases[i].bpp, &span));
        CHECK(span == 64 * 8 * cases[i].bpp);
    }
}

static void TestDepthBias(void)
{
    const struct
    {
        ULONG Format, DbControl, Units;
    } cases[] = {
        {PS4_3D_FMT_D16_UNORM, 0xf0, 0x3f800080},
        {PS4_3D_FMT_D24_UNORM_S8_UINT, 0xe8, 0x3f800001},
        {PS4_3D_FMT_D32_FLOAT, 0x1e9, 0x3f800000},
        {PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 0x1e9, 0x3f800000},
    };
    PS4_WDDM_3D_CMD cmd = {
        .Op = PS4_3D_OP_DRAW, .Topology = PS4_3D_TOPO_TRILIST,
        .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS,
        .DepthBias = {1, -0.5f, 0.25f},
    };
    ULONG words[8];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    for (unsigned i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        cmd.DsvFormat = cases[i].Format;
        ib.Pos = 0;
        CHECK(Ps4WddmEmitDepthBias(&ib, &cmd, TRUE) && ib.Pos == 8 && !ib.Overflow);
        CHECK(words[0] == 0xc0066900 && words[1] == 0x2de);
        CHECK(words[2] == cases[i].DbControl && words[3] == 0x3e800000);
        CHECK(words[4] == 0xc1000000 && words[5] == cases[i].Units);
        CHECK(words[6] == words[4] && words[7] == words[5]);
    }
    ib.Pos = 0;
    cmd.Topology = PS4_3D_TOPO_LINELIST;
    CHECK(!Ps4WddmEmitDepthBias(&ib, &cmd, TRUE) && ib.Pos == 0);
    cmd.Topology = PS4_3D_TOPO_TRISTRIP;
    cmd.DsvFormat = PS4_3D_FMT_UNKNOWN;
    CHECK(!Ps4WddmEmitDepthBias(&ib, &cmd, TRUE) && ib.Pos == 0);
    CHECK(!Ps4WddmEmitDepthBias(&ib, &cmd, FALSE) && ib.Pos == 0);
    cmd.DepthBias.Constant = 0;
    CHECK(Ps4WddmEmitDepthBias(&ib, &cmd, FALSE) && ib.Pos == 8 && !ib.Overflow);
    CHECK(words[2] == 0xe8 && words[4] == 0xc1000000 && words[5] == 0 &&
          words[6] == words[4] && words[7] == 0);
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

static void TestAdjacency(void)
{
    PS4_WDDM_3D_CMD cmd = {
        .Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_ADJACENCY,
    };
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_ADJACENCY;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(Ps4WddmMapTopology(PS4_3D_TOPO_LINELIST_ADJ) == 0x0a);
    CHECK(Ps4WddmMapTopology(PS4_3D_TOPO_LINESTRIP_ADJ) == 0x0b);
    CHECK(Ps4WddmMapTopology(PS4_3D_TOPO_TRILIST_ADJ) == 0x0c);
    CHECK(Ps4WddmMapTopology(PS4_3D_TOPO_TRISTRIP_ADJ) == 0x0d);
    CHECK(Ps4WddmMapTopology(PS4_3D_TOPO_TRISTRIP) == 0x06);
}

static void TestD32S8Span(void)
{
    CHECK(Ps4WddmDsvSpanBytes(9, 256, PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 0) == 5120);
    CHECK(Ps4WddmDsvSpanBytes(9, 256, PS4_3D_FMT_D32_FLOAT, 0) == 4096);
    /* A stencil plane further back, and one inside the depth plane. */
    CHECK(Ps4WddmDsvSpanBytes(9, 256, PS4_3D_FMT_D24_UNORM_S8_UINT, 40) == 40 * 256 + 1024);
    CHECK(Ps4WddmDsvSpanBytes(9, 256, PS4_3D_FMT_D24_UNORM_S8_UINT, 16) == 5120);
    CHECK(Ps4WddmDsvSpanBytes(9, 256, PS4_3D_FMT_D24_UNORM_S8_UINT, 15) == ~0ULL);
}

static void TestSrvPitchSpan(void)
{
    PS4_3D_SRV_BINDING srv = {.Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 64,
                              .Height = 16, .PitchBytes = 256};

    CHECK(Ps4WddmSrvSpanBytes(&srv) == 4096);
    /* A short or zero pitch must not shrink the span below what the GPU reads. */
    srv.PitchBytes = 64;
    CHECK(Ps4WddmSrvSpanBytes(&srv) == 4096);
    srv.PitchBytes = 0;
    CHECK(Ps4WddmSrvSpanBytes(&srv) == 4096);
}

static void TestGpuTimestamp(void)
{
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_TIMESTAMP};
    BOOLEAN write, dsv;
    ULONG words[12] = {0};
    const ULONG eop[] = {0xc0044700, 0x528, 0x34567890, 0x63001234, 0, 0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress), &write, &dsv) &&
          write && !dsv);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress), &write, &dsv));
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress), &write, &dsv));
    CHECK(!Ps4WddmEmitTimestamp(&ib, 0));
    CHECK(!Ps4WddmEmitTimestamp(&ib, 0x123434567894ull));
    CHECK(!Ps4WddmEmitTimestamp(&ib, 1ull << 48));
    CHECK(ib.Pos == 0);

    CHECK(Ps4WddmEmitTimestamp(&ib, 0x123434567890ull));
    CHECK(ib.Pos == RTL_NUMBER_OF(words));
    CHECK(!memcmp(words, eop, sizeof(eop)) && !memcmp(words + RTL_NUMBER_OF(eop), eop, sizeof(eop)));
}

static void TestConditionalExecutionProbe(void)
{
    const ULONGLONG scratch = 0x123434567890ull;
    const ULONG expected[] = {
        0xc0033700, 0x00100500, 0x34567890, 0x1234, 0,
        0xc0033700, 0x00100500, 0x34567894, 0x1234, 1,
        0xc0004200, 0,
        0xc0032200, 0x34567890, 0x1234, 0, 5,
        0xc0033700, 0x00100500, 0x34567898, 0x1234, 10,
        0xc0032200, 0x34567894, 0x1234, 0, 5,
        0xc0033700, 0x00100500, 0x3456789c, 0x1234, 11,
        0xc0033700, 0x00100500, 0x345678a0, 0x1234, 12,
    };
    ULONG words[RTL_NUMBER_OF(expected)] = {0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    Ps4Gfx3dBuildConditionalProbeIb(&ib, scratch, TRUE);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(expected));
    CHECK(!memcmp(words, expected, sizeof(words)));

    ib.Pos = 0;
    Ps4Gfx3dBuildConditionalProbeIb(&ib, scratch, FALSE);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(expected) - 10);
    CHECK(!memcmp(words, expected + 10, sizeof(expected) - 10 * sizeof(ULONG)));

    ib.Pos = 0;
    ib.MaxDwords = 17;
    Ps4Gfx3dBuildConditionalProbeIb(&ib, scratch, TRUE);
    CHECK(ib.Overflow && ib.Pos == 17 && words[16] == 0);
}

static void TestTimestampFrequency(void)
{
    ULONGLONG low, high;

    CHECK(Ps4Gfx3dTimestampHzRange(100, 99, 101, 1000, &low, &high));
    CHECK(low == 970 && high == 1031);
    CHECK(Ps4Gfx3dTimestampHzRange(100, 100, 100, 1000, &low, &high));
    CHECK(low == 980 && high == 1021);
    CHECK(!Ps4Gfx3dTimestampHzRange(0, 99, 101, 1000, &low, &high));
    CHECK(!Ps4Gfx3dTimestampHzRange(100, 1, 101, 1000, &low, &high));
    CHECK(!Ps4Gfx3dTimestampHzRange(100, 101, 99, 1000, &low, &high));
    CHECK(!Ps4Gfx3dTimestampHzRange(100, 99, 101, 0, &low, &high));
    CHECK(!Ps4Gfx3dTimestampHzRange(100, 99, ~0ull, 1000, &low, &high));
    CHECK(!Ps4Gfx3dTimestampHzRange(~0ull / 1000, 99, 101, 1000, &low, &high));
    CHECK(Ps4Gfx3dTimestampHzRange(~0ull / 1000 - 1, 99, 101, 1000, &low, &high));
    CHECK(high > low);

    CHECK(Ps4Gfx3dSelectTimestampHz(99700000, 99900000, 0) == 99800000);
    CHECK(Ps4Gfx3dSelectTimestampHz(99700000, 99900000, 99762000) == 99762000);
    CHECK(!Ps4Gfx3dSelectTimestampHz(99700000, 99900000, 99699999));
    CHECK(!Ps4Gfx3dSelectTimestampHz(99700000, 99900000, 99900001));
    CHECK(Ps4Gfx3dSelectTimestampHz(100000000, 100500000, 0) == 100250000);
    CHECK(!Ps4Gfx3dSelectTimestampHz(100000000, 100500001, 0)); /* too wide to trust the middle */
    CHECK(Ps4Gfx3dSelectTimestampHz(90000000, 110000000, 100000000) == 100000000);
    CHECK(!Ps4Gfx3dSelectTimestampHz(0, 0, 0) && !Ps4Gfx3dSelectTimestampHz(2, 1, 0));
    CHECK(!Ps4Gfx3dSelectTimestampHz(1ull << 32, 1ull << 32, 0));
}

static void TestOcclusionProbeOrdering(void)
{
    const ULONGLONG data = 0x123434567800ull;
    const ULONG expected[] = {
        0xc0031502, 1, 1, 1, 5,
        0xc0004600, 0x407, 0xc0034300, 0x08c40000, 0xffffffff, 0, 10,
        0xc0004200, 0,
        0xc0032200, 0x34567a04, 0x1234, 0, 5,
        0xc0033700, 0x00100500, 0x34567a0c, 0x1234, 1,
        0xc0032200, 0x34567a08, 0x1234, 0, 5,
        0xc0033700, 0x00100500, 0x34567a10, 0x1234, 1,
    };
    const PS4_WDDM_3D_CMD cmd = {.DispatchGroups = {1, 1, 1}};
    ULONG words[RTL_NUMBER_OF(expected)] = {0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    Ps4WddmEmitDispatch(&ib, &cmd, 0, 0, 0);
    Ps4IbOcclusionProbeTail(&ib, data + 516, data + 524);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(expected));
    CHECK(!memcmp(words, expected, sizeof(words)));
}

static void TestOcclusionProbeDrawSequence(void)
{
    PS4_GFX3D_STATE state = {.SlotIsCompute = {0, 0, 0, TRUE}};
    const ULONGLONG address = 0x123434560000ull;

    ProbeDrawCalls = 0;
    ProbeDrawFailAt = 2;
    CHECK(Ps4Gfx3dSubmitOcclusionProbeDrawsLocked(&state, 3, address, 0, 2, 2) == STATUS_SUCCESS);
    CHECK(ProbeDrawCalls == 2 && state.SlotFence[3] == 42 && !state.SlotIsCompute[3]);
    CHECK(ProbeDrawAddress[0] == address && ProbeDrawAddress[1] == address + sizeof(PS4_3D_OCCLUSION_RESULT));
    CHECK(ProbeDrawEmpty[0] && !ProbeDrawEmpty[1]);
    CHECK(!ProbePredicateAddress[0] && !ProbePredicateAddress[1]);

    ProbeDrawCalls = 0;
    ProbeDrawFailAt = 1;
    state.SlotFence[3] = 0;
    CHECK(Ps4Gfx3dSubmitOcclusionProbeDrawsLocked(&state, 3, address, address + 512, 2, 1) == STATUS_IO_TIMEOUT);
    CHECK(ProbeDrawCalls == 2 && state.SlotFence[3] == 41 && !state.SlotIsCompute[3]);
    CHECK(!ProbeDrawEmpty[0] && ProbeDrawEmpty[1]);
    CHECK(ProbePredicateAddress[0] == address + 512 && ProbePredicateAddress[1] == address + 516);
}

static void TestPredicatedDrawRecord(void)
{
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_PREDICATE};
    const UINT offset = FIELD_OFFSET(PS4_WDDM_3D_CMD, PredicateAddress);
    BOOLEAN write, dsv;
    ULONGLONG address;

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_MRT(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && !write && !dsv);
    cmd.PredicateAddress = 0x13ffc;
    CHECK(Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address) && address == 0x23ffc);
    cmd.PredicateAddress = 0x14000;
    CHECK(!Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address));
    cmd.PredicateAddress = 0x10001;
    CHECK(!Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address));
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.PredicateAddress && !Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address));
    cmd.Op = PS4_3D_OP_DISPATCH;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS | PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    cmd.PredicateAddress = 0x10000;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(&cmd));
    CHECK(Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address) && address == 0x20000);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && !write && !dsv);
    cmd.Op = PS4_3D_OP_COPY_2D;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    cmd.SrcPitchBytes = 128;
    cmd.DstPitchBytes = 512;
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv));
    CHECK(Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address) && !address);
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(cmd.SrcPitchBytes == 128 && cmd.DstPitchBytes == 512);

    cmd.Op = PS4_3D_OP_COPY_FROM_BO;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && !PS4_WDDM_3D_CMD_HAS_PREDICATE(&cmd));
    const ULONG resource_ops[] = {PS4_3D_OP_CLEAR_RTV, PS4_3D_OP_CLEAR_DSV, PS4_3D_OP_CLEAR_UAV,
        PS4_3D_OP_BLT_CONVERT, PS4_3D_OP_BLT_VOLUME_SLICE, PS4_3D_OP_COPY_LINEAR, PS4_3D_OP_COPY_2D};
    for (ULONG i = 0; i < RTL_NUMBER_OF(resource_ops); ++i)
    {
        cmd.Op = resource_ops[i];
        cmd.ResourcePredicateAddress = 0x13ffc;
        CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_PREDICATE(&cmd));
        CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
        CHECK(!Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv));
        CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, ResourcePredicateAddress), &write, &dsv) &&
              !write && !dsv);
        CHECK(Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address) && address == 0x23ffc);
        Ps4Zero3dCmdAddresses(&cmd);
        CHECK(!cmd.ResourcePredicateAddress && cmd.SrcPitchBytes == 128 && cmd.DstPitchBytes == 512);
        CHECK(!Ps4WddmTranslatePredicate(FixtureDma, &cmd, &address));
    }
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineSdma);
}

static void TestPredicatedLinearCopy(void)
{
    const ULONGLONG src = 0x1234567800ull, dst = 0x1240000100ull;
    const ULONG expected[] = {
        0xc0055000, 0xe0300000, 0x34567800, 0x12, 0x40000100, 0x12, 0x1ffffc,
        0xc0055000, 0xe0300000, 0x347677fc, 0x12, 0x402000fc, 0x12, 8};
    ULONG words[32];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    ULONG length;

    CHECK(Ps4Gfx7LinearDmaValid(src, dst, 0x200004));
    CHECK(!Ps4Gfx7LinearDmaValid(src, src + 8, 16));
    CHECK(!Ps4Gfx7LinearDmaValid(src, (1ull << 40) - 4, 5));
    CHECK(!Ps4Gfx7LinearDmaValid(src, dst, 0));
    length = Ps4IbBeginPredicate(&ib, 0x123434567800ull);
    Ps4Gfx7EmitLinearDma(&ib, src, dst, 0x200004);
    Ps4IbEndConditional(&ib, length);
    CHECK(!ib.Overflow && words[length] == RTL_NUMBER_OF(expected));
    CHECK(!memcmp(words + length + 1, expected, sizeof(expected)));
}

static void TestPredicatedRectCopy(void)
{
    const ULONGLONG src = 0x10000, dst = 0x20000;
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_COPY_2D, .CopyWidth = 4, .CopyHeight = 2, .CopyBpp = 4,
        .SrcX = 2, .SrcY = 1, .DstX = 1, .DstY = 2, .SrcWidth = 8, .SrcHeight = 4,
        .DstWidth = 8, .DstHeight = 4, .SrcPitchBytes = 40, .DstPitchBytes = 64};
    const ULONG expected[] = {
        0xc0055000, 0xe0300000, 0x10030, 0, 0x20084, 0, 16,
        0xc0055000, 0xe0300000, 0x10058, 0, 0x200c4, 0, 16};
    PS4_3D_COPY_RECT rect;
    ULONG words[RTL_NUMBER_OF(expected)];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4WddmCopyRectLayout(&cmd, &rect));
    CHECK(rect.SrcStart == 48 && rect.SrcEnd == 104 && rect.DstStart == 132 && rect.DstEnd == 212);
    CHECK(Ps4Gfx7RectDmaValid(&rect, src, dst, FALSE));
    CHECK(!Ps4Gfx7RectDmaValid(&rect, src, src - 100, FALSE));
    CHECK(!Ps4Gfx7RectDmaValid(&rect, src, (1ull << 40) - rect.DstEnd + 1, FALSE));
    Ps4Gfx7EmitRectDma(&ib, &cmd, &rect, src, dst);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(expected) && !memcmp(words, expected, sizeof(expected)));
    cmd.CopyFormat = cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    CHECK(PS4_WDDM_3D_CMD_COPY_2D_RAW(&cmd) &&
          PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA(&cmd));
    cmd.RtvFormat = cmd.CopyFormat + 1UL;
    CHECK(!PS4_WDDM_3D_CMD_COPY_2D_RAW(&cmd));

    cmd.SrcPitchBytes = 20;
    CHECK(!Ps4WddmCopyRectLayout(&cmd, &rect));
    cmd.SrcPitchBytes = 40;
    cmd.DstY = 3;
    CHECK(!Ps4WddmCopyRectLayout(&cmd, &rect));

    cmd.SrcX = cmd.DstX = cmd.DstY = 0;
    cmd.SrcWidth = cmd.DstWidth = 4;
    cmd.SrcPitchBytes = cmd.DstPitchBytes = 16;
    CHECK(Ps4WddmCopyRectLayout(&cmd, &rect));
    ib.Pos = 0;
    Ps4Gfx7EmitRectDma(&ib, &cmd, &rect, src, dst);
    CHECK(!ib.Overflow && ib.Pos == 7 && words[2] == 0x10010 && words[4] == 0x20000 && words[6] == 32);

    {
        ULONG tall_words[128 * 7];
        PS4_IB_BUILDER tall = {.Base = tall_words, .MaxDwords = RTL_NUMBER_OF(tall_words)};
        cmd.CopyFormat = cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
        cmd.CopyWidth = 8;
        cmd.CopyHeight = 128;
        cmd.SrcWidth = cmd.DstWidth = 8;
        cmd.SrcHeight = cmd.DstHeight = 16384;
        cmd.SrcPitchBytes = 256;
        cmd.DstPitchBytes = 32;
        cmd.SrcY = cmd.DstY = 0;
        CHECK(Ps4WddmCopyRectLayout(&cmd, &rect));
        Ps4Gfx7EmitRectDma(&tall, &cmd, &rect, src, dst);
        CHECK(!tall.Overflow && tall.Pos == 896);
        cmd.CopyHeight = 129;
        CHECK(PS4_WDDM_3D_CMD_COPY_2D_RAW(&cmd) &&
              !PS4_WDDM_3D_CMD_COPY_2D_RAW_DMA(&cmd));
        /* A 12-byte texel, in rows that are not a whole number of texels. */
        cmd.CopyWidth = cmd.SrcWidth = cmd.DstWidth = 5;
        cmd.CopyHeight = 2;
        cmd.CopyBpp = 12;
        cmd.SrcPitchBytes = 64;
        CHECK(!Ps4WddmCopyRectLayout(&cmd, &rect));
        cmd.DstPitchBytes = 256;
        CHECK(Ps4WddmCopyRectLayout(&cmd, &rect) && rect.RowBytes == 60 && rect.SrcEnd == 124 && rect.DstEnd == 316);
    }
}

static void TestPredicatedDrawPackets(void)
{
    const ULONGLONG address = 0x123434567800ull;
    const ULONG expected[] = {
        0xc0034300, 0x00c40000, 0xffffffff, 0, 10,
        0xc0004200, 0,
        0xc0032200, 0x34567800, 0x1234, 0, 3,
        0xc0012d00, 3, 2, /* DRAW_INDEX_AUTO, 3 vertices */
        0xc0004600, 0x1a, /* Stop statistics outside the conditional region. */
    };
    ULONG words[RTL_NUMBER_OF(expected)];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    ULONG length;

    CHECK(Ps4ValidPredicateAddress(address));
    CHECK(!Ps4ValidPredicateAddress(address + 1) && !Ps4ValidPredicateAddress(0) &&
          !Ps4ValidPredicateAddress(1ull << 48));
    length = Ps4IbBeginPredicate(&ib, address);
    Ps4IbWrite(&ib, 0xc0012d00);
    Ps4IbWrite(&ib, 3);
    Ps4IbWrite(&ib, 2);
    Ps4IbEndConditional(&ib, length);
    Ps4IbEventWrite(&ib, PM4_EVENT_PIPELINESTAT_STOP, PM4_EVENT_INDEX_GENERIC);
    CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(expected));
    CHECK(!memcmp(words, expected, sizeof(words)));

    ib.Pos = 0;
    length = Ps4IbBeginPredicate(&ib, address);
    Ps4IbEndConditional(&ib, length);
    CHECK(ib.Overflow);
}

static ULONG ReadPm4Register(const PS4_IB_BUILDER *ib, ULONG opcode, ULONG reg)
{
    ULONG pos = 0, matches = 0, value = 0;
    while (pos < ib->Pos)
    {
        ULONG header = ib->Base[pos++];
        ULONG count = (header >> 16) & 0x3fff;
        CHECK(header >> 30 == 3 && count < ib->Pos - pos);
        if (((header >> 8) & 0xff) == opcode)
        {
            ULONG start = ib->Base[pos];
            if (reg >= start && reg - start < count)
            {
                value = ib->Base[pos + 1 + reg - start];
                ++matches;
            }
        }
        pos += count + 1;
    }
    CHECK(matches == 1);
    return value;
}

static ULONG ReadPm4RegisterOccurrence(const PS4_IB_BUILDER *ib, ULONG opcode, ULONG reg, ULONG wanted)
{
    ULONG pos = 0, matches = 0, value = 0;
    while (pos < ib->Pos)
    {
        ULONG header = ib->Base[pos++];
        ULONG count = (header >> 16) & 0x3fff;
        CHECK(header >> 30 == 3 && count < ib->Pos - pos);
        if (((header >> 8) & 0xff) == opcode)
        {
            ULONG start = ib->Base[pos];
            if (reg >= start && reg - start < count)
                if (++matches == wanted)
                    value = ib->Base[pos + 1 + reg - start];
        }
        pos += count + 1;
    }
    CHECK(matches >= wanted);
    return value;
}

static void TestMsaaAndResolvePackets(void)
{
    ULONG words[64];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DISPATCH};
    ULONG table[256];
    const ULONG depth = 0x10007;
    ULONG src[8] = {0x12000, 0x00a00000, 0x00020010, 0, 0x7e000};
    const ULONG dst[8] = {0x14000, 0x00a00000, 0x00020010, 0x90100fac, 0x7e000};
    const ULONG resolve[] = {0xc0031502, 3, 2, 1, 5,
        0xc0004600, 0x407, 0xc0034300, 0x08c40000, 0xffffffff, 0, 10};

    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        BOOLEAN per_sample = samples == 8;
        ib.Pos = 0;
        CHECK(Ps4Gfx7EmitZpassControl(&ib, samples));
        CHECK(ReadPm4Register(&ib, 0x69, 1) == (per_sample ? 0x11000132 : 0x11000122));
        ib.Pos = 0;
        CHECK(Ps4Gfx7EmitMsaaRasterState(&ib, samples, 0xfa, per_sample, FALSE, 2, 0x20000));
        CHECK(ReadPm4Register(&ib, 0x69, 0x201) == (per_sample ? 0x13333 : 0x12202));
        CHECK(ReadPm4Register(&ib, 0x69, 0x292) == 3);
        CHECK(ReadPm4Register(&ib, 0x69, 0x293) == (per_sample ? 0x30000 : 0x20000));
        CHECK(ReadPm4Register(&ib, 0x69, 0x2f8) == (per_sample ? 0x30e013 : 0x20c012));
        for (ULONG word = 0; word < 2; ++word)
            CHECK(ReadPm4Register(&ib, 0x69, 0x2f5 + word) == (per_sample ? 0x76543210 : 0x32103210));
        for (ULONG pixel = 0; pixel < 4; ++pixel)
        {
            ULONG reg = 0x2fe + pixel * 4;
            CHECK(ReadPm4Register(&ib, 0x69, reg) == (per_sample ? 0xbd153fd1 : 0x622ae6ae));
            CHECK(ReadPm4Register(&ib, 0x69, reg + 1) == (per_sample ? 0x9773f95b : 0));
            CHECK(!ReadPm4Register(&ib, 0x69, reg + 2) && !ReadPm4Register(&ib, 0x69, reg + 3));
        }
        for (ULONG word = 0; word < 2; ++word)
            CHECK(ReadPm4Register(&ib, 0x69, 0x30e + word) == (per_sample ? 0x00fa00fa : 0x000a000a));
        CHECK(Ps4Gfx7EmitMsaaSurfaceSamples(&ib, samples, 1, 0x20073, &depth));
        CHECK(ReadPm4Register(&ib, 0x69, 0x32c) == (per_sample ? 0x3b073 : 0x32073));
        CHECK(ReadPm4Register(&ib, 0x69, 0x010) == (per_sample ? 0x1000f : 0x1000b));
        src[3] = per_sample ? 0xe0530fac : 0xe0520fac;
        memset(table, 0, sizeof(table));
        CHECK(!Ps4Gfx7PrepareResolveDescriptors(table, src, dst, samples == 4 ? 8 : 4));
        CHECK(!table[0x10] && !table[0x80] && !table[0xc0]);
        CHECK(Ps4Gfx7PrepareResolveDescriptors(table, src, dst, samples));
        CHECK(!memcmp(table + 0x10, src, sizeof(src)) && !memcmp(table + 0x80, dst, sizeof(dst)));
        CHECK(table[0xc0] == 17 && table[0xc1] == 9 && table[0xc2] == 1 && table[0xc3] == 1);
        CHECK(Ps4Gfx7PrepareResolveDispatch(&cmd, 17, 9, samples));
        CHECK(cmd.ThreadGroupSize[0] == 8 && cmd.ThreadGroupSize[1] == 8 && cmd.ThreadGroupSize[2] == 1);
        ib.Pos = 0;
        Ps4WddmEmitDispatch(&ib, &cmd, 0, 0, 0);
        CHECK(!ib.Overflow && ib.Pos == RTL_NUMBER_OF(resolve) && !memcmp(words, resolve, sizeof(resolve)));
    }
    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitZpassControl(&ib, 2) && ib.Pos == 0);
    CHECK(Ps4Gfx7EmitZpassControl(&ib, 1));
    CHECK(ReadPm4Register(&ib, 0x69, 1) == 0x11000102);
    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitMsaaRasterState(&ib, 2, ~0u, FALSE, FALSE, 0, 0) && ib.Pos == 0);
    CHECK(Ps4Gfx7EmitMsaaRasterState(&ib, 4, 0xf, FALSE, TRUE, 2, 0));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2f8) == 0x200012);
    for (ULONG pixel = 0; pixel < 4; ++pixel)
        CHECK(ReadPm4Register(&ib, 0x69, 0x2fe + pixel * 4) == 0);
    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitMsaaSurfaceSamples(&ib, 4, 8, 0, NULL) && ib.Pos == 0);
    CHECK(!Ps4Gfx7PrepareResolveDispatch(&cmd, 17, 9, 1));
    CHECK(!Ps4Gfx7PrepareResolveDispatch(&cmd, 0, 9, 4));
    CHECK(Ps4Gfx7PrepareResolveDispatch(&cmd, 16384, 1, 8) && cmd.DispatchGroups[0] == 2048);
    CHECK(!Ps4Gfx7PrepareResolveDispatch(&cmd, 16385, 1, 8));
}

static void TestPrivateMsaaColorTarget(void)
{
    PS4_GFX7_MSAA_COLOR_LAYOUT layout;
    ULONGLONG base;
    PS4_WDDM_3D_CMD cmd = {.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM, .RtvWidth = 17, .RtvHeight = 9, .RtvPitchBytes = 512};
    PS4_GFX7_MSAA_DRAW_PROBE probe = {.Samples = 4, .Mask = 4, .ColorRows = 64,
        .FmaskPitch = 256, .FmaskRows = 128, .Fmask = 0x12400000, .Cmask = 0x12800000};
    ULONG words[128];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4Gfx7LiverpoolRgba8MsaaLayout(17, 9, 4, &layout));
    CHECK(layout.Color.Pitch == 128 && layout.Color.Rows == 64 && layout.Color.Bytes == 131072);
    CHECK(layout.Fmask.Pitch == 256 && layout.Fmask.Rows == 128 && layout.Fmask.Bytes == 32768);
    CHECK(layout.FmaskOffset == 0x80000 && layout.CmaskOffset == 0x100000 && layout.Bytes == 0x180000);
    CHECK(Ps4Gfx7LiverpoolRgba8MsaaLayout(137, 65, 8, &layout));
    CHECK(layout.Color.Pitch == 256 && layout.Color.Rows == 128 && layout.Color.Bytes == 1048576);
    CHECK(layout.Fmask.Pitch == 256 && layout.Fmask.Rows == 128 && layout.Fmask.Bytes == 131072);
    CHECK(layout.FmaskOffset == 0x180000 && layout.CmaskOffset == 0x200000 && layout.Bytes == 0x280000);
    CHECK(Ps4Gfx7PlaceRgba8Msaa(0x1000001, layout.AllocationBytes, &layout, &base) && base == 0x1200000);
    CHECK(!Ps4Gfx7PlaceRgba8Msaa(0x1000001, layout.AllocationBytes - 1, &layout, &base));
    CHECK(Ps4Gfx7PlaceRgba8Msaa(0x1000000, layout.Bytes, &layout, &base) && base == 0x1000000);
    CHECK(!Ps4Gfx7PlaceRgba8Msaa((1ULL << 40) - 0x200000, layout.Bytes, &layout, &base));
    CHECK(!Ps4Gfx7LiverpoolRgba8MsaaLayout(16384, 16384, 4, &layout));
    CHECK(!Ps4Gfx7LiverpoolRgba8MsaaLayout(16384, 16384, 8, &layout));
    CHECK(!Ps4Gfx7LiverpoolRgba8MsaaLayout(17, 9, 2, &layout));
    CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 8, 8, &layout));
    CHECK(layout.Color.Pitch == 192 && layout.Color.Rows == 128 && layout.Color.Bytes == 0x180000);
    CHECK(layout.Fmask.Pitch == 256 && layout.Fmask.Rows == 128 && layout.Fmask.Bytes == 0x20000);
    CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 4, 16, &layout));
    CHECK(layout.Color.Pitch == 192 && layout.Color.Rows == 96 && layout.Color.Bytes == 0x120000);
    CHECK(!Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 8, 16, &layout));
    CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 4, 1, &layout));
    CHECK(layout.Color.Pitch == 256 && layout.Color.Rows == 128 && layout.Color.Bytes == 0x20000);
    CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, 8, 2, &layout));
    CHECK(layout.Color.Pitch == 256 && layout.Color.Rows == 128 && layout.Color.Bytes == 0x80000);

    CHECK(Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe));
    CHECK(ReadPm4Register(&ib, 0x69, 0x319) == 0x01f0000f);
    CHECK(ReadPm4Register(&ib, 0x69, 0x31a) == 127);
    CHECK(ReadPm4Register(&ib, 0x69, 0x31d) == 0x121ce);
    CHECK(ReadPm4Register(&ib, 0x69, 0x31f) == 0x128000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x321) == 0x124000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x322) == 511);
    CHECK(ReadPm4Register(&ib, 0x69, 0x30e) == 0x00040004);
    probe.FirstSlice = 2;
    probe.CmaskSliceTileMax = 7;
    ib.Pos = 0;
    CHECK(Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe));
    CHECK(ReadPm4Register(&ib, 0x69, 0x31b) == 0x4002);
    CHECK(ReadPm4Register(&ib, 0x69, 0x320) == 7);
    CHECK(ReadPm4Register(&ib, 0x69, 0x321) == 0x124000);
    probe.FirstSlice = 2048;
    ib.Pos = 0;
    CHECK(!Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe) && !ib.Pos);
    probe.FirstSlice = 0;
    probe.CmaskSliceTileMax = 0;
    probe.Fmask++;
    ib.Pos = 0;
    CHECK(!Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe) && !ib.Pos);

    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    cmd.RtvSampleCount = 4;
    cmd.RtvSampleMask = 4;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Gfx7Rgba8TargetLayout(&cmd, &layout));
    CHECK(Ps4Gfx3dPlaceMsaaColor(&cmd, &layout, 0x1001000, &base, &probe) && base == 0x1200000);
    CHECK(Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe));
    CHECK(ReadPm4Register(&ib, 0x69, 0x321) == 0x12800);
    CHECK(ReadPm4Register(&ib, 0x69, 0x30e) == 0x00040004);
    cmd.Op = PS4_3D_OP_CLEAR_RTV;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Gfx7Rgba8TargetLayout(&cmd, &layout));
    CHECK(Ps4Gfx3dPlaceMsaaColor(&cmd, &layout, 0x1001000, &base, &probe) && probe.Mask == MAXULONG);
    cmd.Op = PS4_3D_OP_COPY_2D;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_SO_SLOTS | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    CHECK(!Ps4Gfx7Rgba8TargetLayout(&cmd, &layout));

    /* Draws with a hull or geometry shader or several targets keep their targets in the same fields. */
    static const struct { ULONG Version; BOOLEAN Takes; } layouts[] = {
        {PS4_WDDM_3D_CMD_VERSION_TESS, TRUE}, {PS4_WDDM_3D_CMD_VERSION_TESS_GS, TRUE},
        {PS4_WDDM_3D_CMD_VERSION_POINT_GS, TRUE}, {PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS, TRUE},
        {PS4_WDDM_3D_CMD_VERSION_MRT, TRUE}, {PS4_WDDM_3D_CMD_VERSION_TESS_MRT, TRUE},
        {PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT, TRUE}, {PS4_WDDM_3D_CMD_VERSION_TESS_SO, FALSE},
        {PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO, FALSE},
        {PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT, TRUE}, {PS4_WDDM_3D_CMD_VERSION_VOLUME_MIPS, FALSE}};
    for (ULONG i = 0; i < RTL_NUMBER_OF(layouts); ++i)
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT depth;
        BOOLEAN geometry = layouts[i].Version == PS4_WDDM_3D_CMD_VERSION_TESS_GS ||
            layouts[i].Version == PS4_WDDM_3D_CMD_VERSION_POINT_GS ||
            layouts[i].Version == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS ||
            layouts[i].Version == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT ||
            layouts[i].Version == PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT;
        cmd.PointGs.Layers = 0;
        cmd.DsvWidth = cmd.RtvWidth;
        cmd.DsvHeight = cmd.RtvHeight;
        cmd.DsvPitchBytes = cmd.RtvPitchBytes;
        cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT;
        cmd.Version = layouts[i].Version | PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS |
                      PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR | PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
        CHECK(Ps4Gfx7Rgba8TargetLayout(&cmd, &layout) == layouts[i].Takes);
        CHECK(Ps4Gfx7DsvMsaaLayout(&cmd, &depth) == layouts[i].Takes);
        cmd.PointGs.Layers = 2;
        cmd.PointGs.OutputFlags = geometry ? PS4_3D_GS_WRITES_LAYER : 0;
        if (geometry)
            CHECK(!Ps4Gfx7Rgba8TargetLayout(&cmd, &layout) && !Ps4Gfx7DsvMsaaLayout(&cmd, &depth));
    }
}

/* Every bound target gets the registers of its own planes; the others become invalid. */
static void TestMsaaMrt(void)
{
    static const ULONG formats[PS4_3D_MAX_RTVS] = {
        PS4_3D_FMT_R8G8B8A8_UNORM, PS4_3D_FMT_R16G16B16A16_FLOAT, PS4_3D_FMT_R8_UNORM, PS4_3D_FMT_UNKNOWN,
        PS4_3D_FMT_R32G32_FLOAT, PS4_3D_FMT_R8G8B8A8_UINT, PS4_3D_FMT_R16_FLOAT, PS4_3D_FMT_B8G8R8A8_UNORM};
    PS4_GFX3D_STATE state = {0}, *saved = FixtureDma->Gfx3d;
    const ULONGLONG resource = 0x100000000, stride = 16 << 20;

    FixtureDma->Gfx3d = &state;
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    for (ULONG gap = 0; gap < 2; ++gap) /* Without the first target. */
    {
        PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW,
            .Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR |
                       PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH,
            .RtvSampleCount = samples, .RtvSampleMask = 5, .Ps = {.CodeAddress = 0x10000},
            .DsvFormat = PS4_3D_FMT_D32_FLOAT, .DsvWidth = 137, .DsvHeight = 65,
            .DsvAddress = resource + 9 * stride};
        PS4_WDDM_3D_ADDRS addrs = {0};
        PS4_WDDM_3D_MRT mrt;
        PS4_GFX7_MSAA_DRAW_PROBE msaa = {0};
        PS4_GFX7_MSAA_DEPTH_LAYOUT depth;
        ULONG words[256] = {0};
        PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

        CHECK(Ps4Gfx7LiverpoolDsvMsaaLayout(137, 65, samples, 4, FALSE, &depth));
        cmd.DsvPitchBytes = depth.Z.Pitch * 4;
        for (ULONG slot = gap; slot < PS4_3D_MAX_RTVS; ++slot)
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT layout;
            PS4_3D_RTV_BINDING rtv = {.Address = resource + slot * stride + 0x3000 * slot, .Format = formats[slot],
                                      .Width = 137, .Height = 65, .ColorWriteMask = 15};

            if (rtv.Format == PS4_3D_FMT_UNKNOWN)
                continue;
            CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, samples, Ps4WddmMsaaColorBpp(rtv.Format), &layout));
            rtv.PitchBytes = layout.Color.Pitch * Ps4WddmMsaaColorBpp(rtv.Format);
            cmd.Mrt.ExportMask |= 1UL << slot;
            if (slot != 0)
            {
                cmd.Mrt.Rtvs[slot - 1] = rtv;
                continue;
            }
            cmd.RtvAddress = rtv.Address;
            cmd.RtvFormat = rtv.Format;
            cmd.RtvWidth = rtv.Width;
            cmd.RtvHeight = rtv.Height;
            cmd.RtvPitchBytes = rtv.PitchBytes;
            cmd.ColorWriteMask = rtv.ColorWriteMask;
        }
        state.MsaaResolveProbePassed = state.MsaaIntegerProbePassed = TRUE;
        state.MsaaTargetsEnabled = FALSE;
        CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
        CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
        state.MsaaTargetsEnabled = TRUE;
        CHECK(Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
        CHECK((addrs.Rtv == 0) == (gap != 0) && (msaa.Fmask == 0) == (gap != 0));
        CHECK(msaa.Samples == samples && msaa.Mask == 5 && !msaa.PerSample);

        CHECK(Ps4WddmEmitMsaaMrt(&ib, &mrt, &cmd) && !ib.Overflow);
        for (ULONG slot = 1; slot < PS4_3D_MAX_RTVS; ++slot)
        {
            const ULONG reg = 0x318 + 15 * slot;
            const PS4_3D_RTV_BINDING *rtv = &cmd.Mrt.Rtvs[slot - 1];
            PS4_GFX7_MSAA_COLOR_LAYOUT layout;
            ULONGLONG base;

            if (formats[slot] == PS4_3D_FMT_UNKNOWN)
            {
                CHECK(mrt.Rtvs[slot - 1].Address == 0 && ReadPm4Register(&ib, 0x69, reg + 4) == 0);
                continue;
            }
            CHECK(Ps4Gfx7MsaaTargetLayout(&cmd, rtv->Format, 137, 65, rtv->PitchBytes, &layout));
            base = (rtv->Address + 0x40000000 + PS4_GFX7_MSAA_BASE_ALIGN - 1) & ~(PS4_GFX7_MSAA_BASE_ALIGN - 1ULL);
            CHECK(mrt.Rtvs[slot - 1].Address == base);
            CHECK((ReadPm4Register(&ib, 0x69, reg + 1) & 0x7ff) == layout.Color.Pitch / 8 - 1);
            CHECK(ReadPm4Register(&ib, 0x69, reg + 1) >> 20 == layout.Fmask.Pitch / 8 - 1);
            CHECK(ReadPm4Register(&ib, 0x69, reg + 2) == layout.Color.Pitch * layout.Color.Rows / 64 - 1);
            CHECK(ReadPm4Register(&ib, 0x69, reg + 5) == (samples == 4 ? 0x121ceu : 0x1b1ceu));
            CHECK(ReadPm4Register(&ib, 0x69, reg + 7) == (base + layout.CmaskOffset) >> 8);
            CHECK(ReadPm4Register(&ib, 0x69, reg + 9) == (base + layout.FmaskOffset) >> 8);
        }

        /* Planes that touch the depth, end behind the memory, or have another pitch. */
        const ULONGLONG address = cmd.Mrt.Rtvs[6].Address;
        cmd.Mrt.Rtvs[6].Address = cmd.DsvAddress + 0x1000;
        CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
        cmd.Mrt.Rtvs[6].Address = resource + (256 << 20) - 0x1000;
        CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
        cmd.Mrt.Rtvs[6].Address = address;
        cmd.Mrt.Rtvs[6].PitchBytes += 256;
        CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
        cmd.Mrt.Rtvs[6].PitchBytes -= 256;
        state.MsaaIntegerProbePassed = FALSE;
        CHECK(!Ps4WddmTranslateMrt(FixtureDma, &cmd, &addrs, &mrt, &msaa));
    }
    FixtureDma->Gfx3d = saved;
}

static void TestPrivateMsaaDepthLayout(void)
{
    ULONG tile[32] = {0, 0x800b10, 0x801310};
    const ULONG macro[16] = {0xe8, 0xd4, 0xd0, 0xd0};
    PS4_GFX7_MSAA_DEPTH depth;
    PS4_GFX7_MSAA_DEPTH_LAYOUT layout;
    PS4_WDDM_3D_CMD cmd = {.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM, .RtvWidth = 137, .RtvHeight = 65, .RtvPitchBytes = 1024};
    PS4_GFX7_MSAA_DRAW_PROBE probe = {.Samples = 4, .Depth = &depth, .Stencil = 0x1200000,
        .Mask = 5, .ColorRows = 128, .FmaskPitch = 256, .FmaskRows = 128,
        .Fmask = 0x1280000, .Cmask = 0x1300000};
    ULONG words[128];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4Gfx7LiverpoolMsaaDepth(137, 65, 4, 4, TRUE, tile, macro, &depth));
    CHECK(depth.Z.Pitch == 256 && depth.Z.Rows == 128 && depth.Z.Bytes == 524288);
    CHECK(depth.Stencil.Pitch == 256 && depth.Stencil.Rows == 128 && depth.Stencil.Bytes == 131072);
    CHECK(depth.DepthInfo == 0x001a8c40 && depth.ZInfo == 0x8000200b && depth.StencilInfo == 0x2001);
    CHECK(Ps4WddmEmitMsaaProbeTarget(&ib, &cmd, &probe));
    CHECK(Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 137, 65, 1024, 0,
                        0, 0, 0, 0, &probe));
    CHECK(!ib.Overflow);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2f8) == 0x20c012);
    CHECK(ReadPm4Register(&ib, 0x69, 0x30e) == 0x00050005);
    CHECK(ReadPm4Register(&ib, 0x69, 0x321) == 0x12800);
    CHECK(ReadPm4Register(&ib, 0x69, 0x00f) == 0x001a8c40);
    CHECK(ReadPm4Register(&ib, 0x69, 0x010) == 0x8000200b);
    CHECK(ReadPm4Register(&ib, 0x69, 0x011) == 0x2001);
    CHECK(ReadPm4Register(&ib, 0x69, 0x012) == 0x10000 && ReadPm4Register(&ib, 0x69, 0x014) == 0x10000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x013) == 0x12000 && ReadPm4Register(&ib, 0x69, 0x015) == 0x12000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x016) == 0x781f && ReadPm4Register(&ib, 0x69, 0x017) == 511);
    ib.Pos = 0;
    CHECK(Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 137, 65, 1024, 0,
                        0, 0, 0, 0, NULL));
    CHECK(ReadPm4Register(&ib, 0x69, 0x00f) == 0xc20 && ReadPm4Register(&ib, 0x69, 0x010) == 0x80500003);
    CHECK(ReadPm4Register(&ib, 0x69, 0x013) == 0x10120 && ReadPm4Register(&ib, 0x69, 0x015) == 0x10120);
    CHECK(ReadPm4Register(&ib, 0x69, 0x016) == 0x401f && ReadPm4Register(&ib, 0x69, 0x017) == 287);
    ib.Pos = 0;
    CHECK(Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D24_UNORM_S8_UINT, 137, 65, 1024, 0x300,
                        0, 0, 0, 0, NULL));
    CHECK(ReadPm4Register(&ib, 0x69, 0x012) == 0x10000 && ReadPm4Register(&ib, 0x69, 0x014) == 0x10000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x013) == 0x10300 && ReadPm4Register(&ib, 0x69, 0x015) == 0x10300);
    CHECK(!Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D24_UNORM_S8_UINT, 137, 65, 1024, 0x11f,
                         0, 0, 0, 0, NULL));
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
    cmd.RtvSampleCount = 4;
    cmd.DsvWidth = 137;
    cmd.DsvHeight = 65;
    cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
    cmd.DsvPitchBytes = 1024;
    CHECK(Ps4Gfx7DsvMsaaLayout(&cmd, &layout) && layout.Z.Bytes == 0x80000 &&
          layout.Stencil.Bytes == 0x20000 && layout.StencilOffset == 0x200000);
    CHECK(layout.Bytes == 0x220000 && layout.AllocationBytes == 0x41ffff);
    BOOLEAN write, dsv;
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress), &write, &dsv) && write && dsv);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress), &write, &dsv));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Gfx7DsvMsaaLayout(&cmd, &layout));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress), &write, &dsv) && write && !dsv);
    cmd.Op = PS4_3D_OP_CLEAR_DSV;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    cmd.RtvSampleCount = 8;
    cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Gfx7DsvMsaaLayout(&cmd, &layout));
    CHECK(layout.Bytes == 0x100000 && !layout.StencilOffset && !layout.Stencil.Bytes);
    cmd.DsvPitchBytes = 512;
    CHECK(!Ps4Gfx7DsvMsaaLayout(&cmd, &layout));
    probe.Stencil++;
    ib.Pos = 0;
    CHECK(!Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 137, 65, 1024, 0,
                         0, 0, 0, 0, &probe) && !ib.Pos);
    CHECK(Ps4Gfx7LiverpoolMsaaDepth(17, 9, 8, 2, FALSE, tile, macro, &depth));
    CHECK(depth.Z.Pitch == 128 && depth.Z.Rows == 64 && depth.Z.Bytes == 131072);
    CHECK(depth.DepthInfo == 0x001a0c40 && depth.ZInfo == 0x8000400d && !depth.StencilInfo && !depth.Stencil.Bytes);
    tile[2] = tile[1];
    CHECK(!Ps4Gfx7LiverpoolMsaaDepth(17, 9, 8, 2, FALSE, tile, macro, &depth));
}

static double ModelZ24(float z, BOOLEAN use_float)
{
    return use_float ? z : (ULONG)((double)z * 16777215.0 + 0.5) / 16777215.0;
}

static void TestNativeZ24Precision(void)
{
    /* Float32 can retain all D24 codes if conversion is explicitly applied.
     * This says nothing about the unquantized incoming depth used by DB. */
    for (ULONG code = 0; code <= 0xffffff; ++code)
    {
        float stored = (float)((double)code / 16777215.0);
        CHECK((ULONG)((double)stored * 16777215.0 + 0.5) == code);
    }
    puts("Z24: all 16777216 UNORM codes round-trip through normalized float32");

    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        ULONG tile[32] = {0, 0x800b10, 0x801310};
        const ULONG macro[16] = {0xe8, 0xd4, 0xd0};
        PS4_GFX7_MSAA_DEPTH depth;
        PS4_GFX7_MSAA_DRAW_PROBE probe = {.Samples = samples, .Depth = &depth, .Stencil = 0x1200000};
        PS4_GFX7_MSAA_DEPTH_LAYOUT layout;
        const PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_CLEAR_DSV,
            .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH,
            .DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT, .DsvWidth = 137, .DsvHeight = 65,
            .DsvPitchBytes = 1024, .RtvSampleCount = samples};
        ULONG words[128];
        PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
        CHECK(Ps4Gfx7LiverpoolMsaaDepth(137, 65, samples, 4, TRUE, tile, macro, &depth));
        /* Records keep the float storage; only the probe selects Z_24. */
        CHECK(Ps4Gfx7DsvMsaaLayout(&cmd, &layout) && layout.StencilOffset &&
              !memcmp(&layout.Z, &depth.Z, sizeof(depth.Z)) &&
              !memcmp(&layout.Stencil, &depth.Stencil, sizeof(depth.Stencil)));
        CHECK(Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D24_UNORM_S8_UINT, 137, 65, 1024, 0,
                            0, 0, 0, 0, &probe));
        CHECK(ReadPm4Register(&ib, 0x69, 0x010) == depth.ZInfo && (depth.ZInfo & 3) == CIK_Z_32_FLOAT);
        ib.Pos = 0;
        depth.ZInfo = (depth.ZInfo & ~(3u | CIK_DB_Z_INFO_ZRANGE_PRECISION)) | CIK_Z_24;
        CHECK(Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D24_UNORM_S8_UINT, 137, 65, 1024, 0,
                            0, 0, 0, 0, &probe));
        CHECK(ReadPm4Register(&ib, 0x69, 0x010) == (samples == 4 ? 0x200a : 0x400e));
        CHECK(ReadPm4Register(&ib, 0x69, 0x011) == (samples == 4 ? 0x2001 : 0x4001));
        CHECK(ReadPm4Register(&ib, 0x69, 0x005) == 0); /* DB_HTILE_DATA_BASE */
        ib.Pos = 0;
        CHECK(!Ps4WddmEmitDsv(&ib, 0x1000000, PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 137, 65, 1024, 0,
                             0, 0, 0, 0, &probe));

        enum { Quantized, FloatClear, FloatWrite, CorruptStencilClear, FloatCompare };
        for (ULONG mode = Quantized; mode <= FloatCompare; ++mode)
        {
            double z[8] = {0};
            ULONG s[8] = {0}, mismatches = 0;
            for (ULONG pass = 0; pass < RTL_NUMBER_OF(Ps4Z24ProbeCases); ++pass)
            {
                ULONG observed = 0;
                double incoming = ModelZ24(Ps4Z24ProbeCases[pass].Depth, mode == FloatCompare);
                for (ULONG i = 0; i < samples; ++i)
                {
                    ULONG clear = Ps4Z24ProbeCases[pass].Clear;
                    ULONG ref = Ps4Z24ProbeCases[pass].Ref;
                    ULONG zfunc = Ps4Z24ProbeCases[pass].ZFunc;
                    ULONG sfunc = Ps4Z24ProbeCases[pass].SFunc;
                    if (clear)
                    {
                        if (clear & PS4_3D_CLEAR_DEPTH)
                            z[i] = ModelZ24(Ps4Z24ProbeCases[pass].Depth, mode == FloatClear);
                        if (clear & PS4_3D_CLEAR_STENCIL)
                        {
                            s[i] = ref;
                            if (mode == CorruptStencilClear)
                                z[i] = 0; /* Incorrect stencil clear overwrites depth. */
                        }
                        continue;
                    }
                    if (!(Ps4Z24ProbeCases[pass].Mask & (1u << i)) ||
                        (zfunc == PS4_3D_CMP_EQUAL && incoming != z[i]) ||
                        (zfunc == PS4_3D_CMP_LESS && incoming >= z[i]) ||
                        (sfunc == PS4_3D_CMP_EQUAL && ref != s[i]))
                        continue;
                    ++observed;
                    if (Ps4Z24ProbeCases[pass].WriteDepth)
                        z[i] = ModelZ24(Ps4Z24ProbeCases[pass].Depth, mode == FloatWrite);
                    if (Ps4Z24ProbeCases[pass].StencilPass == PS4_3D_STENCIL_OP_REPLACE)
                        s[i] = ref;
                }
                if (!Ps4Z24ProbeCases[pass].Clear &&
                    observed != (samples / 2) * Ps4Z24ProbeCases[pass].Coverage)
                {
                    ++mismatches;
                    printf("Z24 %ux model %lu: %s observed=%u expected=%lu\n", (unsigned)samples,
                           (unsigned long)mode, Ps4Z24ProbeCases[pass].Name, (unsigned)observed,
                           (unsigned long)((samples / 2) * Ps4Z24ProbeCases[pass].Coverage));
                }
            }
            CHECK(mismatches == (mode == Quantized ? 0u : 1u));
        }
    }
}

static void TestPrivateMsaaDepthSrvDescriptor(void)
{
    const PS4_3D_SRV_BINDING dst_binding = {.Format = PS4_3D_FMT_R32_FLOAT,
        .Width = 137, .Height = 65, .PitchBytes = 192 * sizeof(ULONG)};
    ULONG src[8], dst[8], bound[8], table[PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG) + 4];
    PS4_GFX7_MSAA_DEPTH depth;
    PS4_GFX7_MSAA_DEPTH_LAYOUT layout;
    PS4_GFX7_MSAA_COLOR_LAYOUT color;
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV};
    PS4_3D_SRV_BINDING srv = {.Width = 137, .Height = 65, .DepthOrArray = 1, .MipLevels = 1};
    const ULONGLONG z_mc = 0x1202000000ULL;
    HW_RING gfx = {.Config = {.TileModeArray = {0, 0x800b10, 0x801310},
                              .MacroTileModeArray = {0xe8, 0xd4, 0xd0, 0xd0}}};
    PS4_GFX3D_STATE state = {.Gfx = &gfx};
    PS4_WDDM_3D_ADDRS addrs = {.PsSrvs = {[3] = z_mc}, .MsaaSrvMask = 1u << 3};

    Ps4WddmBuildSrvDesc(z_mc + PS4_GFX7_MSAA_BASE_ALIGN, &dst_binding, dst);
    for (ULONG bpp = 2; bpp <= 4; bpp *= 2)
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        const BOOLEAN d16 = bpp == 2;
        CHECK(Ps4Gfx7LiverpoolMsaaDepth(137, 65, samples, bpp, FALSE,
              gfx.Config.TileModeArray, gfx.Config.MacroTileModeArray, &depth));
        Ps4Gfx3dBuildMsaaDepthSrv(z_mc, 137, 65, samples, bpp, FALSE, &depth, src);
        CHECK(src[0] == 0x12020000 && src[1] == (d16 ? 0x00200000 : 0x1c400000));
        CHECK(src[2] == 0x00100088 && src[4] == 0x001fe000);
        CHECK(src[3] == (samples == 4 ? 0xe0120204 : 0xe0230204));
        CHECK(!src[5] && !src[6] && !src[7]);
        if (d16)
        {
            CHECK(!Ps4Gfx7PrepareResolveDescriptors(table, src, dst, samples));
            CHECK(Ps4Gfx7PrepareMsaaReadDescriptors(table, src, dst, samples, MAXULONG, samples - 1));
            CHECK(!Ps4Gfx7PrepareMsaaReadDescriptors(table, src, dst, samples, MAXULONG, samples));
        }
        else
            CHECK(Ps4Gfx7PrepareResolveDescriptors(table, src, dst, samples));
        CHECK(!memcmp(table + PS4_3D_CS_TBL_SRV_OFFSET / sizeof(ULONG), src, sizeof(src)));

        ULONGLONG span, base;
        srv.Format = d16 ? PS4_3D_FMT_D16_UNORM : PS4_3D_FMT_D32_FLOAT;
        srv.PitchBytes = 256 * bpp;
        srv.Flags = (samples == 4 ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT;
        srv.ByteSize = d16 ? (samples == 4 ? 0x23ffff : 0x27ffff) :
                             (samples == 4 ? 0x27ffff : 0x2fffff);
        cmd.Op = PS4_3D_OP_DRAW;
        CHECK(Ps4Gfx7DepthSrvPatchSpan(&cmd, &srv, 0, &span) && span == srv.ByteSize);
        CHECK(!Ps4Gfx7DepthSrvPatchSpan(&cmd, &srv, 256, &span));
        cmd.Op = PS4_3D_OP_DISPATCH;
        CHECK(Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout) && layout.Z.Bytes == depth.Z.Bytes);
        CHECK(Ps4Gfx7PlaceMsaa(z_mc - 1, span, layout.Z.Bytes, &base) && base == z_mc);
        CHECK(!Ps4Gfx7PlaceMsaa(z_mc + 1, span - 1, layout.Z.Bytes, &base));
        CHECK(!Ps4Gfx7Rgba8SrvLayout(&cmd, &srv, &color));
        cmd.PsSrvs[3] = srv;
        state.MsaaDepthSrvProbePassed = d16;
        state.MsaaD16SrvProbePassed = !d16;
        CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 3, bound));
        state.MsaaDepthSrvProbePassed = !d16;
        state.MsaaD16SrvProbePassed = d16;
        CHECK(Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 3, bound));
        CHECK(!memcmp(bound, src, sizeof(src)));
        ++addrs.PsSrvs[3];
        CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 3, bound));
        --addrs.PsSrvs[3];
        gfx.Config.MacroTileModeArray[samples == 4 ? 1 : 2] ^= 2;
        CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 3, bound));
        gfx.Config.MacroTileModeArray[samples == 4 ? 1 : 2] ^= 2;
        ++srv.MipLevels;
        CHECK(!Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout));
        --srv.MipLevels;
        --srv.PitchBytes;
        CHECK(!Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout));
        ++srv.PitchBytes;
        --srv.ByteSize;
        CHECK(!Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout));
        ++srv.ByteSize;
        srv.Flags |= PS4_3D_SRV_MSAA_CENTER;
        CHECK(!Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout));
        srv.Flags &= ~PS4_3D_SRV_MSAA_CENTER;
        cmd.Op = PS4_3D_OP_CLEAR_UAV;
        CHECK(!Ps4Gfx7DepthSrvLayout(&cmd, &srv, &layout));
    }
}

static void TestMsaaD32S8Srvs(void)
{
    const ULONGLONG z_mc = 0x1202000000ULL;
    const PS4_3D_SRV_BINDING dst_binding = {.Format = PS4_3D_FMT_R32G32B32A32_UINT,
        .Width = 137, .Height = 65, .PitchBytes = 192 * 4 * sizeof(ULONG)};
    HW_RING gfx = {.Config = {.TileModeArray = {0, 0x800b10, 0x801310},
                              .MacroTileModeArray = {0xe8, 0xd4, 0xd0}}};
    PS4_GFX3D_STATE state = {.Gfx = &gfx, .Initialized = TRUE, .ShaderBo = {.GpuMcAddr = 0x123434560000ull},
        .MsaaDepthSrvProbePassed = TRUE, .MsaaD16SrvProbePassed = TRUE};
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW, .Version = PS4_WDDM_3D_CMD_VERSION |
        PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV,
        .DsvFormat = PS4_3D_FMT_D32_FLOAT_S8X24_UINT, .DsvWidth = 137, .DsvHeight = 65,
        .DsvPitchBytes = 1024};
    PS4_WDDM_3D_ADDRS addrs = {.MsaaSrvMask = 3};
    ULONG desc[2][8], dst[8], table[PS4_3D_CS_TBL_UAV_DIM_OFFSET / sizeof(ULONG) + 4];
    ULONG ib_slot[1024];
    const ULONG rect[] = {1, 0, 2, 1};
    ULONG pixels[] = {0, 0xc2, 0, 0, 0, 0xa7, 0, 0, 0xfeed, 0xfeed, 0xfeed, 0xfeed};

    Ps4WddmBuildSrvDesc(z_mc + 2 * PS4_GFX7_MSAA_BASE_ALIGN, &dst_binding, dst);
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        PS4_GFX7_MSAA_DEPTH_LAYOUT dsv;
        cmd.RtvSampleCount = samples;
        CHECK(Ps4Gfx7DsvMsaaLayout(&cmd, &dsv));
        for (ULONG slot = 0; slot < 2; ++slot)
        {
            ULONGLONG span;
            PS4_GFX7_MSAA_DEPTH_LAYOUT layout;
            PS4_3D_SRV_BINDING *srv = &cmd.PsSrvs[slot];
            *srv = (PS4_3D_SRV_BINDING){.Format = slot ? PS4_3D_FMT_MSAA_D32S8_S : PS4_3D_FMT_MSAA_D32S8_Z,
                .Width = 137, .Height = 65, .DepthOrArray = 1, .MipLevels = 1,
                .Flags = (samples == 4 ? 2u : 3u) << PS4_3D_SRV_MSAA_SHIFT,
                .PitchBytes = slot ? 256u : 1024u, .ByteSize = dsv.AllocationBytes};
            CHECK(Ps4Gfx7DepthSrvLayout(&cmd, srv, &layout) && layout.Bytes == dsv.Bytes &&
                  layout.StencilOffset == dsv.StencilOffset);
            CHECK(Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 0, &span) && span == dsv.AllocationBytes);
            CHECK(!Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, dsv.StencilOffset, &span));
            CHECK(Ps4Gfx7PlaceD32S8Srv(z_mc - 255, &layout, srv->Format, &addrs.PsSrvs[slot]));
            CHECK(addrs.PsSrvs[slot] == z_mc + (slot ? dsv.StencilOffset : 0));
            CHECK(!Ps4Gfx7PlaceD32S8Srv((1ULL << 40) - PS4_GFX7_MSAA_BASE_ALIGN,
                                       &layout, srv->Format, &addrs.PsSrvs[slot]));
            state.MsaaD32S8SrvsProbePassed = FALSE;
            CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, slot, desc[slot]));
            state.MsaaD32S8SrvsProbePassed = TRUE;
            CHECK(Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, slot, desc[slot]));
            CHECK(desc[slot][0] == (addrs.PsSrvs[slot] >> 8));
            CHECK(desc[slot][1] == (slot ? 0x10100000u : 0x1c400000u));
            CHECK(desc[slot][3] == ((samples == 4 ? 0xe0120000u : 0xe0230000u) | (slot ? 0x20u : 0x204u)));
            CHECK(desc[slot][4] == 0x1fe000u);
            srv->ByteSize = dsv.Z.Bytes + PS4_GFX7_MSAA_BASE_ALIGN - 1;
            CHECK(!Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 0, &span));
            srv->ByteSize = dsv.AllocationBytes;
            srv->PitchBytes = slot ? 1024u : 256u;
            CHECK(!Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 0, &span));
            srv->PitchBytes = slot ? 256u : 1024u;
            srv->Flags = 0;
            CHECK(!Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 0, &span));
        }
        CHECK(Ps4Gfx7PrepareMsaaReadDescriptors(table, desc[1], dst, samples, MAXULONG, samples - 1));
        for (ULONG sample = 0; sample < samples; ++sample)
        {
            ULONGLONG mc;
            PS4_IB_BUILDER ib = {.Base = ib_slot + PS4_WDDM_3D_SLOT_IB_OFF / sizeof(ULONG)};
            CHECK(Ps4Gfx3dBuildResolveIb(&state, desc[1], dst, samples, sample, NULL, 0, ib_slot, sizeof(ib_slot),
                                       0x123432100000ull, &mc, &ib.Pos) == STATUS_SUCCESS);
            CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345614);
            CHECK(ReadPm4Register(&ib, 0x76, 0x242) == sample);
        }
        CHECK(!Ps4Gfx7PrepareResolveDescriptors(table, desc[1], dst, samples));
        CHECK(!Ps4Gfx7PrepareMsaaReadDescriptors(table, desc[1], dst, samples, 0, 0));
        desc[1][3] = (desc[1][3] & ~(31u << 20)) | (14u << 20);
        CHECK(!Ps4Gfx7PrepareMsaaReadDescriptors(table, desc[1], dst, samples, MAXULONG, 0));
    }
    CHECK(Ps4Gfx7CheckMsaaStencilRect(pixels, 3, 1, 2, 1, 0xc2, 0xa7, 0xfeed, rect) == 0);
    pixels[4] = pixels[5];
    pixels[5] = 0;
    pixels[11] = 0;
    CHECK(Ps4Gfx7CheckMsaaStencilRect(pixels, 3, 1, 2, 1, 0xc2, 0xa7, 0xfeed, rect) == 2);
    puts("PASS: D32S8 MSAA plane gating, exact relocation, descriptors and integer sample dispatch (4x/8x)");
}

static void TestPrivateArrayCopyPlan(void)
{
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT layout;
        CHECK(Ps4Gfx7LiverpoolRgba8MsaaLayout(137, 65, samples, &layout));
        for (ULONG fmask = 0; fmask <= 1; ++fmask)
        {
            const PS4_GFX7_MSAA_PLANE *plane = fmask ? &layout.Fmask : &layout.Color;
            ULONG bytes, dst;
            CHECK(Ps4Gfx7ProbeMsaaCopyRun(plane->Bytes, 2, 2, 0, &dst, &bytes));
            CHECK(!dst && bytes == plane->Bytes);
            CHECK(!Ps4Gfx7ProbeMsaaCopyRun(plane->Bytes, 2, 3, 1, &dst, &bytes));
            CHECK(!Ps4Gfx7ProbeMsaaCopyRun(plane->Bytes, 2, 3, plane->Bytes, &dst, &bytes));
            for (ULONG sample = 0; sample < (fmask ? 1 : samples); ++sample)
            for (ULONG y = 0; y < plane->Rows; y += 7)
            for (ULONG x = 0; x < plane->Pitch; x += 5)
            {
                ULONGLONG src, expected;
                CHECK(Ps4Gfx7ProbeMsaaArrayOffset(plane, samples, fmask, 5, 2, x, y, sample, &src));
                CHECK(Ps4Gfx7ProbeMsaaArrayOffset(plane, samples, fmask, 5, 3, x, y, sample, &expected));
                ULONG offset = (ULONG)(src - 2ULL * plane->Bytes);
                ULONG cursor = offset & ~2047U;
                CHECK(Ps4Gfx7ProbeMsaaCopyRun(plane->Bytes, 2, 3, cursor, &dst, &bytes));
                CHECK(bytes == 2048 && dst + bytes <= plane->Bytes && dst != cursor);
                CHECK(3ULL * plane->Bytes + dst + (offset - cursor) == expected);
            }
        }
    }
}

static void TestPrivateArrayRelocation(void)
{
    const ULONGLONG base = 0x810000, patch = 0x1100, aligned = 0xa00000, limit = 1ULL << 40;
    const ULONGLONG bias = aligned - base;
    PS4_GFX7_MSAA_PROBE_VIEW view = {137, 65, 4, 5, 2, 2, TRUE};
    PS4_GFX7_MSAA_PROBE_RELOCATION r, singleton;
    PS4_GFX7_MSAA_PROBE_LAYOUT layout;
    ULONG absolute;

    CHECK(Ps4Gfx7ProbeMsaaLayout(&view, &layout));
    CHECK(layout.FmaskOffset == 0x280000 && layout.Bytes == 0x2a8000);
    CHECK(!Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + layout.Bytes - 1, patch, &r));
    CHECK(!Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + layout.Bytes, patch + 1, &r));
    CHECK(!Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + layout.Bytes, ~0ULL, &r));
    CHECK(Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + layout.Bytes, patch, &r));
    CHECK(r.ColorBase == aligned && r.Color[0] == aligned >> 8 && r.Fmask[0] == (aligned + 0x280000) >> 8);
    CHECK(r.Color[3] == 0xf0e20fac && r.Fmask[3] == 0xd0e00924);
    CHECK(r.Color[4] == 0x1fe004 && r.Fmask[4] == 0x1fe004);
    CHECK(r.Color[5] == 0x6002 && r.Fmask[5] == 0x6002);

    CHECK(Ps4Gfx7ProbeMsaaLoadInBounds(&view, 136, 64, 1, 3, &absolute) && absolute == 3);
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 0, 2, 0, &absolute) && absolute == 3);
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 0, MAXULONG, 0, &absolute));
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 137, 0, 0, 0, &absolute));
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 65, 0, 0, &absolute));
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, MAXULONG, 0, 0, 0, &absolute));
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 0, 0, 4, &absolute));

    view.First = 4;
    view.Count = 1;
    CHECK(!Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + 0x88000, patch, &singleton));
    CHECK(Ps4Gfx7RelocateProbeMsaaView(&view, base, bias + layout.Bytes, patch, &singleton));
    CHECK(singleton.Color[0] == r.Color[0] && singleton.Fmask[0] == r.Fmask[0]);
    CHECK(singleton.Color[4] == r.Color[4] && singleton.Color[5] == 0x8004 && singleton.Fmask[5] == 0x8004);
    CHECK(Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 0, 0, 0, &absolute) && absolute == 4);
    CHECK(!Ps4Gfx7ProbeMsaaLoadInBounds(&view, 0, 0, 1, 0, &absolute));
    view.Count = 2;
    CHECK(!Ps4Gfx7ProbeMsaaLayout(&view, &layout));
    view.Count = 1;
    view.Samples = 8;
    view.HasFmask = FALSE;
    CHECK(!Ps4Gfx7RelocateProbeMsaaView(&view, limit - 0x400000, 0x500000, 0, &r));
    CHECK(Ps4Gfx7RelocateProbeMsaaView(&view, limit - 0x600000, 0x600000, 0, &r));
    CHECK(!r.Layout.FmaskOffset && !r.Fmask[0] && r.Color[3] == 0xf0e30fac);
    view.Width = view.Height = 4096;
    view.Layers = 2048;
    CHECK(!Ps4Gfx7ProbeMsaaLayout(&view, &layout));
}

static void TestPrivateResolveIb(void)
{
    const ULONGLONG slot_mc = 0x123432100000ull, shader_mc = 0x123434560000ull;
    PS4_GFX3D_STATE state = {.Initialized = TRUE, .ShaderBo = {.GpuMcAddr = shader_mc}};
    ULONG slot[PS4_GFX3D_IB_SLOT_BYTES / sizeof(ULONG)], dwords;
    ULONGLONG mc;
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_RESOLVE_RGBA8, .CopyFormat = PS4_3D_FMT_R8G8B8A8_UNORM,
        .SrcWidth = 137, .SrcHeight = 65, .SrcPitchBytes = 1024,
        .DstWidth = 137, .DstHeight = 65, .DstPitchBytes = 768, .CopyBpp = 8};
    PS4_WDDM_3D_ADDRS addrs = {.Src = 0x1001000, .Dst = 0x2000000};
    BOOLEAN write, dsv;
    ULONG src[8] = {0x12000, 0x00a00000, 0x00020010, 0, 0x7e000};
    const ULONG dst[8] = {0x14000, 0x00a00000, 0x00020010, 0x90100fac, 0x7e000};
    const ULONG dispatch[] = {0xc0031502, 3, 2, 1, 5,
        0xc0004600, 0x407, 0xc0034300, 0x08c40000, 0xffffffff, 0, 10};
    const ULONG array_load[] = {0x7e040203, 0x7e060202, 0xf0007f00, 0x00060400};

    CHECK(!memcmp(Ps4GcnCsMsaaArraySample + 13, array_load, sizeof(array_load)));
    const ULONG first_branch = 12;
    CHECK((Ps4GcnCsSrgbResolve[first_branch] >> 16) == 0xbf88);
    CHECK(first_branch + 1 + (Ps4GcnCsSrgbResolve[first_branch] & 0xffff) == RTL_NUMBER_OF(Ps4GcnCsSrgbResolve) - 1);
    CHECK(Ps4GcnCsSrgbResolve[RTL_NUMBER_OF(Ps4GcnCsSrgbResolve) - 1] == 0xbf810000);

    memset(slot, 0, sizeof(slot));
    CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, 4, MAXULONG, NULL, 0, slot, sizeof(slot), slot_mc + 4,
                               &mc, &dwords) == STATUS_INVALID_PARAMETER);
    CHECK(!mc && !dwords && !slot[0x10] && !slot[0x80] && !slot[0x100]);
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        PS4_IB_BUILDER ib = {.Base = slot + PS4_WDDM_3D_SLOT_IB_OFF / sizeof(ULONG)};
        src[3] = samples == 4 ? 0xe0520fac : 0xe0530fac;
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, MAXULONG, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_SUCCESS);
        CHECK(mc == slot_mc + PS4_WDDM_3D_SLOT_IB_OFF && dwords &&
              dwords <= RTL_NUMBER_OF(slot) - PS4_WDDM_3D_SLOT_IB_OFF / sizeof(ULONG));
        ib.Pos = dwords;
        CHECK(!memcmp(slot + 0x10, src, sizeof(src)) && !memcmp(slot + 0x80, dst, sizeof(dst)));
        CHECK(slot[0xc0] == 17 && slot[0xc1] == 9);
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == (samples == 4 ? 0x34345612 : 0x34345613));
        CHECK(ReadPm4Register(&ib, 0x76, 0x20d) == 0x12);
        CHECK(ReadPm4Register(&ib, 0x76, 0x212) == 0x000f0102);
        CHECK(ReadPm4Register(&ib, 0x76, 0x213) == 0x13a0);
        CHECK(ReadPm4Register(&ib, 0x76, 0x207) == 8 && ReadPm4Register(&ib, 0x76, 0x208) == 8 &&
              ReadPm4Register(&ib, 0x76, 0x209) == 1);
        CHECK(ReadPm4Register(&ib, 0x76, 0x240) == 0x32100000);
        CHECK(ReadPm4Register(&ib, 0x76, 0x241) == 0x1234);
        CHECK(dwords >= RTL_NUMBER_OF(dispatch) &&
              !memcmp(ib.Base + dwords - RTL_NUMBER_OF(dispatch), dispatch, sizeof(dispatch)));
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, samples, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        CHECK(!mc && !dwords);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, samples - 1, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_SUCCESS);
        ib.Pos = dwords;
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345614);
        CHECK(ReadPm4Register(&ib, 0x76, 0x242) == samples - 1);
        ULONG fmask[8];
        CHECK(Ps4Gfx7BuildFmaskDesc(0x180000, 17, 9, 256, samples, fmask));
        CHECK(fmask[0] == 0x1800 && fmask[1] == (samples == 4 ? 0x13100000 : 0x13600000));
        CHECK(fmask[2] == 0x20010 && fmask[3] == 0x90e00924 && fmask[4] == 0x1fe000);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, MAXULONG, fmask, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, samples - 1, fmask, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_SUCCESS);
        ib.Pos = dwords;
        CHECK(!memcmp(slot + 0x18, fmask, sizeof(fmask)));
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345615);
        CHECK(ReadPm4Register(&ib, 0x76, 0x242) == samples - 1);
        CHECK(ReadPm4Register(&ib, 0x76, 0x243) == (samples == 4 ? 2 : 3));

        const ULONG unorm = src[1];
        src[1] |= 9U << 26;
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, MAXULONG, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_SUCCESS);
        ib.Pos = dwords;
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345616);
        CHECK(ReadPm4Register(&ib, 0x76, 0x242) == samples);
        CHECK(ReadPm4Register(&ib, 0x76, 0x243) == (samples == 4 ? 0x3e800000 : 0x3e000000));
        CHECK(slot[0x11] == src[1] && slot[0x81] == dst[1]);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, 0, fmask, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        ULONG wrong_dst[8];
        memcpy(wrong_dst, dst, sizeof(wrong_dst));
        wrong_dst[1] |= 9U << 26;
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, wrong_dst, samples, MAXULONG, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        src[1] = unorm | (4U << 26);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, MAXULONG, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        src[1] = unorm;

        src[3] = (src[3] & 0x000fffff) | 0xf0e00000;
        src[4] |= 4;
        src[5] = 2 | (3u << 13);
        CHECK(Ps4Gfx3dBuildResolveIb(&state, src, dst, samples, 0, NULL, 0, slot, sizeof(slot), slot_mc,
                                   &mc, &dwords) == STATUS_INVALID_PARAMETER);
        CHECK(Ps4Gfx3dBuildMsaaReadIb(&state, src, dst, samples, 0, 2, NULL, 0, slot, sizeof(slot), slot_mc,
                                    &mc, &dwords) == STATUS_INVALID_PARAMETER);
        CHECK(Ps4Gfx3dBuildMsaaReadIb(&state, src, dst, samples, samples - 1, 1, NULL, 0,
                                    slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
        ib.Pos = dwords;
        CHECK(mc == slot_mc + PS4_WDDM_3D_SLOT_IB_OFF &&
              !memcmp(slot + 0x10, src, sizeof(src)));
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x3434561a);
        CHECK(ReadPm4Register(&ib, 0x76, 0x242) == samples - 1 && ReadPm4Register(&ib, 0x76, 0x243) == 1);
        CHECK(dwords >= RTL_NUMBER_OF(dispatch) &&
              !memcmp(ib.Base + dwords - RTL_NUMBER_OF(dispatch), dispatch, sizeof(dispatch)));
        CHECK(!Ps4Gfx7BuildProbeFmaskArrayDesc(0x180000, 17, 9, 256, samples, 5, 4, 2, fmask));
        CHECK(Ps4Gfx7BuildProbeFmaskArrayDesc(0x180000, 17, 9, 256, samples, 5, 2, 2, fmask));
        CHECK(fmask[0] == 0x1800 && fmask[3] == 0xd0e00924 && fmask[4] == 0x1fe004 && fmask[5] == src[5]);
        CHECK(Ps4Gfx7ProbeFmaskWord(samples, 0) == (samples == 4 ? 0xe4 : 0x76543210));
        CHECK(Ps4Gfx7ProbeFmaskWord(samples, 3) == (samples == 4 ? 0x93 : 0x21076543));
        CHECK(Ps4Gfx7ProbeFmaskWord(samples, samples == 4 ? 1 : 4) ==
              (samples == 4 ? 0x39 : 0x32107654));
        fmask[5] ^= 1;
        CHECK(Ps4Gfx3dBuildMsaaReadIb(&state, src, dst, samples, 0, 1, fmask, 0,
                                    slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
        CHECK(!mc && !dwords);
        fmask[5] ^= 1;
        const PS4_GFX7_MSAA_PROBE_VIEW view = {17, 9, samples, 5, 2, 2, TRUE};
        PS4_GFX7_MSAA_PROBE_RELOCATION relocation;
        CHECK(Ps4Gfx7RelocateProbeMsaaView(&view, 0x1010000, 0x1000000, 0x1000, &relocation));
        CHECK(Ps4Gfx3dBuildMsaaReadIb(&state, relocation.Color, dst, samples, samples - 1, 1, relocation.Fmask, 0,
                                    slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
        ib.Pos = dwords;
        CHECK(!memcmp(slot + 0x10, relocation.Color, sizeof(relocation.Color)));
        CHECK(!memcmp(slot + 0x18, relocation.Fmask, sizeof(relocation.Fmask)));
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x3434561c);
        CHECK(ReadPm4Register(&ib, 0x76, 0x242) == samples - 1 && ReadPm4Register(&ib, 0x76, 0x243) == 1);
        src[4] &= ~0x1fff;
        src[5] = 0;
        src[3] = (src[3] & 0x000fffff) | 0xe0e00000;
        for (ULONG number = 4; number <= 5; ++number)
        {
            src[1] = unorm | (number << 26);
            memcpy(wrong_dst, dst, sizeof(wrong_dst));
            wrong_dst[1] = (dst[1] & ~0x3ff00000UL) | (0xeUL << 20) | (number << 26);
            CHECK(Ps4Gfx3dBuildResolveIb(&state, src, wrong_dst, samples, MAXULONG, NULL, 0,
                                       slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
            CHECK(Ps4Gfx3dBuildResolveIb(&state, src, wrong_dst, samples, samples - 1, fmask, 0,
                                       slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
            CHECK(Ps4Gfx3dBuildResolveIb(&state, src, wrong_dst, samples, samples - 1, NULL, 0,
                                       slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
            ib.Pos = dwords;
            CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345614);
            CHECK(slot[0x11] == src[1] && slot[0x81] == wrong_dst[1]);
            wrong_dst[1] ^= 1UL << 26;
            CHECK(Ps4Gfx3dBuildResolveIb(&state, src, wrong_dst, samples, samples - 1, NULL, 0,
                                       slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
        }
        src[1] = unorm;
    }
    CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress), &write, &dsv) && !write);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress), &write, &dsv) && write);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress), &write, &dsv));
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK(slot[0x10] == 0x12000 && slot[0x13] == 0xe0e30fac && slot[0x80] == 0x20000);
    CHECK(slot[0xc0] == 137 && slot[0xc1] == 65);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(&cmd), &write, &dsv) && !write);
    addrs.Predicate = 0x4000001;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
    addrs.Predicate = 0x4000000;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    const ULONG *conditional = NULL;
    for (ULONG pos = 0; pos < dwords;)
    {
        const ULONG *packet = slot + PS4_WDDM_3D_SLOT_IB_OFF / sizeof(ULONG) + pos;
        ULONG size = ((packet[0] >> 16) & 0x3fff) + 2;
        CHECK(packet[0] >> 30 == 3 && size <= dwords - pos);
        if (packet[0] == 0xc0032200)
        {
            CHECK(!conditional && dwords - pos >= 12);
            conditional = packet;
        }
        pos += size;
    }
    CHECK(conditional && conditional[1] == 0x4000000 && conditional[4] == 5);
    CHECK(conditional[5] == 0xc0031502 && conditional[6] == 18 && conditional[7] == 9 &&
          conditional[8] == 1 && conditional[9] == 5 && conditional[10] == 0xc0004600);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    addrs.Predicate = 0;
    cmd.CopyFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK(slot[0x13] == 0xe0e30fac && (slot[0x83] & 0xfff) == 0xfac);
    cmd.CopyFormat = PS4_3D_FMT_R8G8B8A8_SRGB;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK((slot[0x11] & 0x3ff00000) == 0x24a00000 && (slot[0x81] & 0x3ff00000) == 0x00a00000);
    PS4_IB_BUILDER srgb_ib = {.Base = slot + PS4_WDDM_3D_SLOT_IB_OFF / sizeof(ULONG), .Pos = dwords};
    CHECK(ReadPm4Register(&srgb_ib, 0x76, 0x20c) == 0x34345616);
    cmd.CopyFormat = PS4_3D_FMT_R10G10B10A2_UNORM;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK((slot[0x11] & 0x3ff00000) == 0x00900000 && slot[0x11] == slot[0x81]);
    cmd.CopyFormat = PS4_3D_FMT_R11G11B10_FLOAT;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK((slot[0x11] & 0x3ff00000) == 0x1c600000 && slot[0x11] == slot[0x81]);
    cmd.CopyFormat = PS4_3D_FMT_R16G16B16A16_FLOAT;
    cmd.SrcPitchBytes = 1536;
    cmd.DstPitchBytes = 1536;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK((slot[0x11] & 0x3ff00000) == 0x1cc00000 && slot[0x11] == slot[0x81]);
    CHECK((slot[0x14] >> 13) == 191);
    cmd.CopyFormat = PS4_3D_FMT_R32G32B32A32_FLOAT;
    cmd.CopyBpp = 4;
    cmd.SrcPitchBytes = cmd.DstPitchBytes = 3072;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_SUCCESS);
    CHECK((slot[0x11] & 0x3ff00000) == 0x1ce00000 && slot[0x11] == slot[0x81]);
    cmd.CopyBpp = 8;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);
    cmd.SrcPitchBytes = 1024;
    cmd.DstPitchBytes = 768;
    cmd.CopyFormat = PS4_3D_FMT_B8G8R8A8_UNORM;
    addrs.Dst = 0x1200000;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_ADDRESS);
    addrs.Dst = 0x2000000;
    cmd.DstPitchBytes = 544;
    CHECK(Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), slot_mc, &mc, &dwords) == STATUS_INVALID_PARAMETER);

    ULONG words[16];
    PS4_IB_BUILDER copy = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    PS4_GFX7_MSAA_COLOR_LAYOUT layout;
    ULONGLONG color_src, color_dst;
    cmd.Op = PS4_3D_OP_COPY_MSAA_RGBA8;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_WDDM_3D_CMD_PREDICATE_PATCH_OFFSET(&cmd), &write, &dsv) && !write);
    CHECK(Ps4Gfx3dMsaaTransferAddresses(&cmd, &addrs, &layout, &color_src, &color_dst) == STATUS_INVALID_PARAMETER);
    cmd.DstPitchBytes = cmd.SrcPitchBytes;
    addrs.Dst = 0x2001000;
    CHECK(Ps4Gfx3dMsaaTransferAddresses(&cmd, &addrs, &layout, &color_src, &color_dst) == STATUS_SUCCESS);
    CHECK(color_src == 0x1200000 && color_dst == 0x2200000);
    Ps4Gfx7EmitLinearDma(&copy, color_src, color_dst, layout.Color.Bytes);
    CHECK(copy.Pos == 7 && !copy.Overflow && words[0] == 0xc0055000);
    CHECK(words[2] == 0x1200000 && words[4] == 0x2200000 && words[6] == 0x100000);
    cmd.CopyFormat = PS4_3D_FMT_D32_FLOAT_S8X24_UINT;
    ULONGLONG source_span, target_span;
    CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &source_span, &target_span) &&
          source_span == 0x43ffff && target_span == source_span);
    copy.Pos = 0;
    CHECK(Ps4Gfx3dMsaaCopyDepth(&copy, &cmd, &addrs) && copy.Pos == 14 && !copy.Overflow);
    CHECK(words[2] == 0x1200000 && words[4] == 0x2200000 && words[6] == 0x100000);
    CHECK(words[9] == 0x1400000 && words[11] == 0x2400000 && words[13] == 0x40000);
    cmd.CopyFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    copy.Pos = 0;
    CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &source_span, &target_span) &&
          source_span == 0x43ffff && target_span == source_span);
    CHECK(Ps4Gfx3dMsaaCopyDepth(&copy, &cmd, &addrs) && copy.Pos == 14 && words[13] == 0x40000);
    addrs.Dst = addrs.Src + 0x200000;
    copy.Pos = 0;
    CHECK(!Ps4Gfx3dMsaaCopyDepth(&copy, &cmd, &addrs) && !copy.Pos);

    PS4_3D_SRV_BINDING binding = {.Format = PS4_3D_FMT_R8G8B8A8_UNORM,
        .Width = 137, .Height = 65, .PitchBytes = 1024, .ByteSize = layout.AllocationBytes,
        .DepthOrArray = 1, .MipLevels = 1, .Flags = 3UL << PS4_3D_SRV_MSAA_SHIFT};
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(!Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_SRV;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
    Ps4WddmBuildSrvDesc(color_src, &binding, src);
    Ps4Gfx3dSetMsaaSrv(binding.Flags, src);
    CHECK(src[0] == 0x12000 && src[3] == 0xe0e30fac && src[4] == 0x1fe000);
    binding.Format = PS4_3D_FMT_B8G8R8A8_UNORM;
    CHECK(Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
    Ps4WddmBuildSrvDesc(color_src, &binding, src);
    Ps4Gfx3dSetMsaaSrv(binding.Flags, src);
    CHECK(src[3] == 0xe0e30f2e);
    binding.Flags |= PS4_3D_SRV_MSAA_CENTER;
    CHECK(Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
    Ps4Gfx3dSetMsaaSrv(binding.Flags, src);
    CHECK(src[3] == 0xe0e30f2e && src[7] == 1);
    binding.ByteSize--;
    CHECK(!Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
}

static void TestMsaaIntegerClearPacking(void)
{
    const float uint_color[4] = {-3.5f, 17.5f, 300.0f, 42.75f};
    const float sint_color[4] = {-300.0f, -18.5f, 126.75f, 3.5f};
    const float ties[4] = {-1.5f, -2.5f, 2.5f, 3.5f};
    ULONG packed[4];

    CHECK(Ps4Gfx7PackMsaaIntegerClear(uint_color, PS4_3D_FMT_R8G8B8A8_UINT, packed) == 2);
    CHECK(packed[0] == 0x00110000 && packed[1] == 0x002a00ff);
    CHECK(Ps4Gfx7PackMsaaIntegerClear(sint_color, PS4_3D_FMT_R8G8B8A8_SINT, packed) == 2);
    CHECK(packed[0] == 0xffeeff80 && packed[1] == 0x0003007e);
    Ps4Gfx7PackMsaaIntegerClear(ties, PS4_3D_FMT_R8G8B8A8_SINT, packed);
    CHECK(packed[0] == 0xfffeffff && packed[1] == 0x00030002);

    /* The boot probe must expect what the clear path writes. */
    for (UINT i = 0; i < RTL_NUMBER_OF(Ps4MsaaIntegerProbeCases); ++i)
    {
        Ps4Gfx7PackMsaaIntegerClear(Ps4MsaaIntegerProbeCases[i].Color, Ps4MsaaIntegerProbeCases[i].Format, packed);
        CHECK(Ps4MsaaIntegerProbeCases[i].Expected ==
              ((packed[0] & 0xff) | ((packed[0] >> 8) & 0xff00) |
               ((packed[1] & 0xff) << 16) | ((packed[1] << 8) & 0xff000000)));
    }
}

static void TestSlicedMsaaSrv(void)
{
    const ULONGLONG limit = 1ULL << 40;
    const ULONG page = 1UL << PS4_GFX7_MSAA_SLICE_PAGE_SHIFT;
    const ULONG align = PS4_GFX7_MSAA_BASE_ALIGN;
    PS4_GFX3D_STATE state = {0};
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV};
    PS4_WDDM_3D_ADDRS addrs = {.MsaaSrvMask = 1UL};
    PS4_3D_SRV_BINDING *srv = &cmd.PsSrvs[0];

    for (ULONG samples = 4; samples <= 8; samples *= 2)
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT layout, checked;
        ULONGLONG span, base;
        ULONG image[8];
        CHECK(Ps4Gfx7LiverpoolRgba8MsaaLayout(137, 65, samples, &layout));
        ULONG stride = (layout.AllocationBytes + page - 1) & ~(page - 1);
        CHECK(samples != 8 || stride % align != 0);
        *srv = (PS4_3D_SRV_BINDING){.Width = 137, .Height = 65, .PitchBytes = layout.Color.Pitch * 4,
            .Format = samples == 4 ? PS4_3D_FMT_R8G8B8A8_UNORM : PS4_3D_FMT_B8G8R8A8_UNORM,
            .ByteSize = 3 * stride, .DepthOrArray = 3, .MipLevels = 1,
            .Flags = PS4_3D_SRV_MSAA_ARRAY | PS4_3D_SRV_MSAA_CENTER |
                     ((samples == 4 ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT)};
        CHECK(Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride, &span) && span == 3 * stride);
        CHECK(!Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride + page, &span));
        --srv->ByteSize;
        CHECK(!Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride, &span));
        ++srv->ByteSize;
        srv->Flags ^= PS4_3D_SRV_MSAA_ARRAY;
        CHECK(!Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride, &span));
        srv->Flags ^= PS4_3D_SRV_MSAA_ARRAY;
        CHECK(Ps4Gfx7Rgba8SrvLayout(&cmd, srv, &checked));
        CHECK(!Ps4Gfx7PlaceColorSrv(srv, &checked, limit - span + page, &base, NULL));
        CHECK(!Ps4Gfx7PlaceColorSrv(srv, &checked, 2 * stride + 256, &base, NULL));

        state.ExperimentalMsaaArrayEnabled = FALSE;
        addrs.PsSrvs[0] = (1ULL << 36) + 2 * stride + page;
        CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 0, image));
        /* This gate alone covers two formats. */
        CHECK(!Ps4Gfx3dMsaaArrayEnabled(&state, srv->Format));
        state.ExperimentalMsaaArrayEnabled = TRUE;
        CHECK(Ps4Gfx3dMsaaArrayEnabled(&state, srv->Format));
        CHECK(!Ps4Gfx3dMsaaArrayEnabled(&state, PS4_3D_FMT_R16G16B16A16_FLOAT));
        CHECK(!Ps4Gfx3dMsaaArrayEnabled(&state, PS4_3D_FMT_D32_FLOAT));
        for (ULONG phase = 0; phase < align; phase += page)
        {
            ULONGLONG raw = (1ULL << 36) + 2 * stride + phase;
            addrs.PsSrvs[0] = raw;
            CHECK(Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 0, image));
            CHECK(image[3] >> 28 == 14 && (image[4] & 0x1fff) == 0 && image[5] == 0);
            CHECK((image[7] & 1) == 1);
            ULONG step = ((image[7] >> 1) & 0xfffff) * (page / 256);
            ULONG first = image[0] - (image[7] >> 21) * (page / 256);
            for (ULONG layer = 0; layer < srv->DepthOrArray; ++layer)
            {
                ULONG address = (first + layer * step + align / 256 - 1) & ~(align / 256 - 1);
                CHECK(Ps4Gfx7PlaceRgba8Msaa(raw + layer * stride, stride, &layout, &base));
                CHECK((ULONGLONG)address * 256 == base);
            }
        }
    }
}

/* Slices of depth, stencil and the other color formats, from a view at slice 2. */
static void TestSlicedMsaaSrvFormats(void)
{
    static const ULONG formats[] = {PS4_3D_FMT_D16_UNORM, PS4_3D_FMT_D32_FLOAT, PS4_3D_FMT_MSAA_D32S8_Z,
                                    PS4_3D_FMT_MSAA_D32S8_S, PS4_3D_FMT_R16G16B16A16_FLOAT, PS4_3D_FMT_R8_UINT};
    const ULONG page = 1UL << PS4_GFX7_MSAA_SLICE_PAGE_SHIFT, align = PS4_GFX7_MSAA_BASE_ALIGN;
    HW_RING gfx = {.Config = {.TileModeArray = {0, 0x800b10, 0x801310},
                              .MacroTileModeArray = {0xe8, 0xd4, 0xd0}}};
    PS4_GFX3D_STATE state = {.Gfx = &gfx, .MsaaResolveProbePassed = TRUE, .MsaaDepthSrvProbePassed = TRUE,
        .MsaaD16SrvProbePassed = TRUE, .MsaaD32S8SrvsProbePassed = TRUE, .MsaaFormatsProbePassed = TRUE};
    PS4_GFX3D_STATE *const saved = FixtureDma->Gfx3d;
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW,
        .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV};
    PS4_WDDM_3D_ADDRS addrs = {.MsaaSrvMask = 1UL};
    PS4_3D_SRV_BINDING *srv = &cmd.PsSrvs[0];

    FixtureDma->Gfx3d = &state;
    for (ULONG samples = 4; samples <= 8; samples *= 2)
    for (ULONG i = 0; i < RTL_NUMBER_OF(formats); ++i)
    {
        const BOOLEAN split = Ps4WddmIsMsaaD32S8Srv(formats[i]);
        const BOOLEAN stencil = formats[i] == PS4_3D_FMT_MSAA_D32S8_S;
        const ULONG depth_bpp = Ps4WddmMsaaDepthSrvBpp(formats[i]);
        ULONG allocation, bytes, pitch, offset = 0, stride, image[8];
        ULONGLONG span, base;

        if (depth_bpp)
        {
            PS4_GFX7_MSAA_DEPTH_LAYOUT layout;
            CHECK(Ps4Gfx7LiverpoolDsvMsaaLayout(137, 65, samples, split ? 4 : depth_bpp, split, &layout));
            allocation = layout.AllocationBytes;
            bytes = layout.Bytes;
            pitch = stencil ? layout.Stencil.Pitch : layout.Z.Pitch * depth_bpp;
            offset = stencil ? layout.StencilOffset : 0;
        }
        else
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT layout;
            const ULONG bpp = Ps4WddmMsaaColorBpp(formats[i]);
            CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, samples, bpp, &layout));
            allocation = layout.AllocationBytes;
            bytes = layout.Bytes;
            pitch = layout.Color.Pitch * bpp;
        }
        stride = (allocation + page - 1) & ~(page - 1);
        *srv = (PS4_3D_SRV_BINDING){.Address = 0x100000000ULL + 2 * stride, .Width = 137, .Height = 65,
            .PitchBytes = pitch, .Format = formats[i], .ByteSize = 3 * stride, .DepthOrArray = 3, .MipLevels = 1,
            .Flags = PS4_3D_SRV_MSAA_ARRAY | ((samples == 4 ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT)};
        CHECK((depth_bpp ? Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 2 * stride, &span) :
                           Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride, &span)) && span == 3 * stride);
        CHECK(!(depth_bpp ? Ps4Gfx7DepthSrvPatchSpan(&cmd, srv, 2 * stride + page, &span) :
                            Ps4Gfx7ColorSrvPatchSpan(&cmd, srv, 2 * stride + page, &span)));

        state.MsaaTargetsEnabled = FALSE;
        state.ExperimentalMsaaArrayEnabled = TRUE;
        CHECK(!Ps4WddmTranslateMsaaSrv(FixtureDma, &cmd, srv, &addrs.PsSrvs[0]));
        addrs.PsSrvs[0] = (1ULL << 36) + 2 * stride;
        CHECK(!Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 0, image));
        state.MsaaTargetsEnabled = TRUE;
        state.ExperimentalMsaaArrayEnabled = FALSE;
        CHECK(Ps4WddmTranslateMsaaSrv(FixtureDma, &cmd, srv, &addrs.PsSrvs[0]));
        CHECK(addrs.PsSrvs[0] == srv->Address + 0x40000000);
        for (ULONG phase = 0; phase < align; phase += 16 * page)
        {
            const ULONGLONG raw = (1ULL << 36) + 2 * stride + phase;
            addrs.PsSrvs[0] = raw;
            CHECK(Ps4Gfx3dBuildBoundSrvDesc(&state, &cmd, &addrs, 0, image));
            CHECK(image[3] >> 28 == 14 && ((image[3] >> 16) & 15) == (samples == 4 ? 2 : 3));
            CHECK((image[4] & 0x1fff) == 0 && image[5] == 0 && (image[7] & 1) == 0);
            const ULONG step = ((image[7] >> 1) & 0xfffff) * (page / 256);
            const ULONG first = image[0] - (image[7] >> 21) * (page / 256);
            for (ULONG layer = 0; layer < srv->DepthOrArray; ++layer)
            {
                const ULONG address = (first + layer * step + align / 256 - 1) & ~(align / 256 - 1);
                CHECK(Ps4Gfx7PlaceMsaa(raw + layer * stride, stride, bytes, &base));
                CHECK((ULONGLONG)address * 256 == base + offset);
            }
        }
    }
    FixtureDma->Gfx3d = saved;
}

static void TestTypedMsaaColorPackets(void)
{
    PS4_GFX3D_STATE state = {0};
    static const struct
    {
        ULONG Format, ImageType, CbType, Swizzle, IntegerExport;
    } cases[] = {
        {PS4_3D_FMT_R8G8B8A8_SRGB, 9, 6, 0xfac, 0},
        {PS4_3D_FMT_B8G8R8A8_SRGB, 9, 6, 0xf2e, 0},
        {PS4_3D_FMT_R8G8B8A8_UINT, 4, 4, 0xfac, 7},
        {PS4_3D_FMT_R8G8B8A8_SINT, 5, 5, 0xfac, 8},
    };

    for (ULONG samples = 4; samples <= 8; samples *= 2)
    for (UINT i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        PS4_GFX7_MSAA_COLOR_LAYOUT reference, layout;
        PS4_WDDM_CB_FMT cb;
        ULONG image[8];
        ULONGLONG src_span, dst_span;
        CHECK(Ps4Gfx7LiverpoolRgba8MsaaLayout(137, 65, samples, &reference));
        const ULONG pitch = reference.Color.Pitch * 4;
        PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW,
            .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR |
                       PS4_WDDM_3D_CMD_VERSION_MSAA_SRV,
            .RtvFormat = cases[i].Format, .RtvWidth = 137, .RtvHeight = 65,
            .RtvPitchBytes = pitch, .RtvSampleCount = samples};
        CHECK(Ps4Gfx7Rgba8TargetLayout(&cmd, &layout) && layout.Bytes == reference.Bytes);
        CHECK(!Ps4Gfx3dMsaaFormatQualified(&state, cases[i].Format));
        state.MsaaFormatsProbePassed = TRUE;
        CHECK(Ps4Gfx3dMsaaFormatQualified(&state, cases[i].Format) == (cases[i].Format == PS4_3D_FMT_B8G8R8A8_SRGB));
        state.MsaaFormatsProbePassed = FALSE;
        state.MsaaSrgbProbePassed = TRUE;
        CHECK(Ps4Gfx3dMsaaFormatQualified(&state, cases[i].Format) == (cases[i].Format == PS4_3D_FMT_R8G8B8A8_SRGB));
        state.MsaaSrgbProbePassed = FALSE;
        state.MsaaIntegerProbePassed = TRUE;
        CHECK(Ps4Gfx3dMsaaFormatQualified(&state, cases[i].Format) == (cases[i].IntegerExport != 0));
        state.MsaaIntegerProbePassed = FALSE;
        CHECK(Ps4WddmMapCbFormat(cmd.RtvFormat, &cb) && cb.NumberType == cases[i].CbType &&
              cb.BlendBypass == (cases[i].IntegerExport != 0));
        CHECK(Ps4WddmNarrowIntegerExport(cmd.RtvFormat) == cases[i].IntegerExport);

        PS4_3D_SRV_BINDING binding = {.Format = cases[i].Format, .Width = 137, .Height = 65,
            .PitchBytes = pitch, .ByteSize = reference.AllocationBytes, .DepthOrArray = 1, .MipLevels = 1,
            .Flags = (samples == 4 ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT};
        CHECK(Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout) && layout.Bytes == reference.Bytes);
        if (cases[i].Format == PS4_3D_FMT_R8G8B8A8_SRGB)
        {
            cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER;
            CHECK(!Ps4Gfx7Rgba8TargetLayout(&cmd, &layout));
            binding.Flags |= PS4_3D_SRV_MSAA_CENTER;
            CHECK(!Ps4Gfx7Rgba8SrvLayout(&cmd, &binding, &layout));
            binding.Flags &= ~PS4_3D_SRV_MSAA_CENTER;
        }
        Ps4WddmBuildSrvDesc(0x1200000, &binding, image);
        Ps4Gfx3dSetMsaaSrv(binding.Flags, image);
        CHECK(((image[1] >> 26) & 0xf) == cases[i].ImageType && (image[3] & 0xfff) == cases[i].Swizzle);
        CHECK(((image[3] >> 16) & 0xf) == (samples == 4 ? 2U : 3U));

        cmd = (PS4_WDDM_3D_CMD){.Op = PS4_3D_OP_COPY_MSAA_RGBA8, .CopyFormat = cases[i].Format,
            .CopyBpp = samples, .SrcWidth = 137, .DstWidth = 137, .SrcHeight = 65, .DstHeight = 65,
            .SrcPitchBytes = pitch, .DstPitchBytes = pitch};
        CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &src_span, &dst_span) &&
              src_span == reference.AllocationBytes && dst_span == src_span);
        cmd.Op = PS4_3D_OP_RESOLVE_RGBA8;
        CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &src_span, &dst_span) == (cases[i].IntegerExport == 0));
        cmd.CopyFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
        CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &src_span, &dst_span) &&
              src_span == reference.AllocationBytes && dst_span == (ULONGLONG)pitch * 65);
    }
}

static void TestOpaqueMsaaFormats(void)
{
    static const struct { ULONG Format, Bpp, ResolveBpp, Swizzle; } cases[] = {
        {PS4_3D_FMT_B5G6R5_UNORM, 2, 2, 0x32E}, {PS4_3D_FMT_B8G8R8X8_UNORM, 4, 4, 0x32E},
        {PS4_3D_FMT_B8G8R8X8_SRGB, 4, 0, 0x32E},
    };
    PS4_GFX3D_STATE state = {.MsaaFormatsProbePassed = TRUE};

    for (UINT i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        const ULONG format = cases[i].Format;
        PS4_3D_SRV_BINDING binding = {.Format = format, .Width = 137, .Height = 65, .DepthOrArray = 1, .MipLevels = 1,
                                      .PitchBytes = 1024};
        ULONG image[8];

        CHECK(Ps4WddmIsMsaaOpaqueFormat(format) && !Ps4WddmIsMsaaExtendedFormat(format));
        CHECK(Ps4WddmIsMsaaStandardPatternFormat(format));
        CHECK(Ps4WddmMsaaColorBpp(format) == cases[i].Bpp && Ps4WddmMsaaResolveBpp(format) == cases[i].ResolveBpp);
        state.MsaaOpaqueFormatsProbePassed = FALSE;
        CHECK(!Ps4Gfx3dMsaaFormatQualified(&state, format) && !Ps4Gfx3dMsaaSrvFormatQualified(&state, format));
        state.MsaaOpaqueFormatsProbePassed = TRUE;
        CHECK(Ps4Gfx3dMsaaFormatQualified(&state, format) && Ps4Gfx3dMsaaSrvFormatQualified(&state, format));
        /* Shaders read blue from the lowest bits and 1 for alpha. */
        Ps4WddmBuildSrvDesc(0x1200000, &binding, image);
        CHECK((image[3] & 0xfff) == cases[i].Swizzle);
    }
}

static void TestExtendedMsaaFormats(void)
{
    static const struct
    {
        ULONG Format, Bpp, Bits;
        BOOLEAN Signed, Resolves;
        ULONG ReadType; /* Image data and number format of the resolve, in storage order. */
    } cases[] = {
        {PS4_3D_FMT_A8_UNORM, 1, 0, FALSE, TRUE, 1},
        {PS4_3D_FMT_R8_SNORM, 1, 0, FALSE, TRUE, 1 | 1 << 6},
        {PS4_3D_FMT_R8G8_SNORM, 2, 0, FALSE, TRUE, 3 | 1 << 6},
        {PS4_3D_FMT_R16_SNORM, 2, 0, FALSE, TRUE, 2 | 1 << 6},
        {PS4_3D_FMT_R8G8B8A8_SNORM, 4, 0, FALSE, TRUE, 10 | 1 << 6},
        {PS4_3D_FMT_R16G16_SNORM, 4, 0, FALSE, TRUE, 5 | 1 << 6},
        {PS4_3D_FMT_B8G8R8A8_SRGB, 4, 0, FALSE, TRUE, 10 | 9 << 6},
        {PS4_3D_FMT_R16G16B16A16_SNORM, 8, 0, FALSE, TRUE, 12 | 1 << 6},
        {PS4_3D_FMT_R8_UINT, 1, 8, FALSE, FALSE, 0}, {PS4_3D_FMT_R8_SINT, 1, 8, TRUE, FALSE, 0},
        {PS4_3D_FMT_R8G8_UINT, 2, 8, FALSE, FALSE, 0}, {PS4_3D_FMT_R8G8_SINT, 2, 8, TRUE, FALSE, 0},
        {PS4_3D_FMT_R16_UINT, 2, 16, FALSE, FALSE, 0}, {PS4_3D_FMT_R16_SINT, 2, 16, TRUE, FALSE, 0},
        {PS4_3D_FMT_R10G10B10A2_UINT, 4, 10, FALSE, FALSE, 0},
        {PS4_3D_FMT_R16G16_UINT, 4, 16, FALSE, FALSE, 0}, {PS4_3D_FMT_R16G16_SINT, 4, 16, TRUE, FALSE, 0},
        {PS4_3D_FMT_R32_UINT, 4, 32, FALSE, FALSE, 0}, {PS4_3D_FMT_R32_SINT, 4, 32, TRUE, FALSE, 0},
        {PS4_3D_FMT_R16G16B16A16_UINT, 8, 16, FALSE, FALSE, 0}, {PS4_3D_FMT_R16G16B16A16_SINT, 8, 16, TRUE, FALSE, 0},
        {PS4_3D_FMT_R32G32_UINT, 8, 32, FALSE, FALSE, 0}, {PS4_3D_FMT_R32G32_SINT, 8, 32, TRUE, FALSE, 0},
        {PS4_3D_FMT_R32G32B32A32_UINT, 16, 32, FALSE, FALSE, 0}, {PS4_3D_FMT_R32G32B32A32_SINT, 16, 32, TRUE, FALSE, 0},
    };
    static const float color[4] = {-70000.0f, 17.5f, 5.0e9f, 42.75f};
    PS4_GFX3D_STATE state = {.Initialized = TRUE, .ShaderBo = {.GpuMcAddr = 0xf400000000ULL}};
    static ULONG slot[PS4_WDDM_3D_SLOT_MIN_BYTES / 4];
    ULONG extended = 0;

    for (ULONG format = 0; format < 128; ++format)
        extended += Ps4WddmIsMsaaExtendedFormat(format);
    CHECK(extended == RTL_NUMBER_OF(cases));
    for (UINT i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        const ULONG format = cases[i].Format, bits = cases[i].Bits;
        PS4_WDDM_CB_FMT cb;
        ULONG packed[4];
        BOOLEAN is_signed;

        CHECK(Ps4WddmIsMsaaExtendedFormat(format) && Ps4WddmIsMsaaStandardPatternFormat(format));
        CHECK(Ps4WddmMsaaColorBpp(format) == cases[i].Bpp);
        CHECK(Ps4WddmMsaaResolveBpp(format) == (cases[i].Resolves ? cases[i].Bpp : 0));
        CHECK(Ps4WddmIntegerFormatBits(format, &is_signed) == bits && is_signed == cases[i].Signed);
        CHECK(Ps4WddmMapCbFormat(format, &cb) && cb.BlendBypass == (bits != 0));
        state.MsaaResolveProbePassed = state.MsaaSrgbProbePassed = state.MsaaIntegerProbePassed = TRUE;
        state.MsaaFormatsProbePassed = FALSE;
        CHECK(!Ps4Gfx3dMsaaFormatQualified(&state, format) && !Ps4Gfx3dMsaaSrvFormatQualified(&state, format));
        state.MsaaFormatsProbePassed = TRUE;
        CHECK(Ps4Gfx3dMsaaFormatQualified(&state, format) && Ps4Gfx3dMsaaSrvFormatQualified(&state, format));

        CHECK(Ps4Gfx7PackMsaaIntegerClear(color, format, packed) == (!bits ? 0u : bits == 32 ? 4u : 2u));
        CHECK((Ps4WddmNarrowIntegerExport(format) != 0) == (bits != 0 && bits != 32));
        if (bits == 32)
            CHECK(packed[0] == (is_signed ? (ULONG)-70000 : 0) && packed[1] == 17 &&
                  packed[2] == (is_signed ? 0x7fffffffu : 0xffffffffu) && packed[3] == 42);
        else if (bits == 16)
            CHECK(packed[0] == (is_signed ? 0x00118000u : 0x00110000u) &&
                  packed[1] == (is_signed ? 0x002a7fffu : 0x002affffu));
        else if (bits == 10)
            CHECK(packed[0] == 0x00110000 && packed[1] == 0x000303ff);

        for (ULONG samples = 4; samples <= 8; samples *= 2)
        {
            PS4_GFX7_MSAA_COLOR_LAYOUT layout, checked;
            PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_CLEAR_RTV,
                .Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR,
                .RtvFormat = format, .RtvWidth = 137, .RtvHeight = 65, .RtvSampleCount = samples};
            PS4_WDDM_3D_ADDRS addrs = {.Src = 0x1000000, .Dst = 0x5000000};
            ULONGLONG ib_mc, src_span, dst_span;
            ULONG ib_dwords;

            if (samples == 8 && cases[i].Bpp == 16)
            {
                CHECK(!Ps4Gfx7Rgba8TargetLayout(&cmd, &checked));
                continue;
            }
            CHECK(Ps4Gfx7LiverpoolColorMsaaLayout(137, 65, samples, cases[i].Bpp, &layout));
            cmd.RtvPitchBytes = layout.Color.Pitch * cases[i].Bpp;
            CHECK(Ps4Gfx7Rgba8TargetLayout(&cmd, &checked) && checked.AllocationBytes == layout.AllocationBytes);
            cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_CENTER;
            CHECK(!Ps4Gfx7Rgba8TargetLayout(&cmd, &checked));

            cmd = (PS4_WDDM_3D_CMD){.Op = PS4_3D_OP_RESOLVE_RGBA8, .CopyFormat = format, .CopyBpp = samples,
                .SrcWidth = 137, .DstWidth = 137, .SrcHeight = 65, .DstHeight = 65,
                .SrcPitchBytes = layout.Color.Pitch * cases[i].Bpp, .DstPitchBytes = 256 * cases[i].Bpp};
            CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &src_span, &dst_span) == cases[i].Resolves);
            CHECK((Ps4Gfx3dBuildWddmResolveIb(&state, &cmd, &addrs, slot, sizeof(slot), 0x2000000,
                                             &ib_mc, &ib_dwords) == STATUS_SUCCESS) == cases[i].Resolves);
            if (cases[i].Resolves)
            {
                const ULONG *src = slot + PS4_3D_CS_TBL_SRV_OFFSET / 4, *dst = slot + PS4_3D_CS_TBL_UAV_OFFSET / 4;
                CHECK(((src[1] >> 20) & 0x3ff) == cases[i].ReadType && (src[3] & 7) == 4 && (dst[3] & 7) == 4);
                CHECK(((dst[1] >> 20) & 0x3ff) == (cases[i].ReadType & ~(9u << 6)) ||
                      ((dst[1] >> 20) & 0x3ff) == cases[i].ReadType);
                CHECK(((dst[1] >> 26) & 15) != 9);
            }
            cmd.Op = PS4_3D_OP_COPY_MSAA_RGBA8;
            cmd.DstPitchBytes = cmd.SrcPitchBytes;
            CHECK(Ps4Gfx7MsaaTransferSpans(&cmd, &src_span, &dst_span) &&
                  src_span == layout.AllocationBytes && dst_span == src_span);

            if (bits)
            {
                PS4_3D_SRV_BINDING binding = {.Format = format, .Width = 137, .Height = 65,
                    .PitchBytes = layout.Color.Pitch * cases[i].Bpp, .DepthOrArray = 1, .MipLevels = 1};
                ULONG src[8], dst[8], table[0x100] = {0};
                Ps4WddmBuildSrvDesc(0x1000000, &binding, src);
                Ps4Gfx3dSetMsaaSrv((samples == 4 ? 2UL : 3UL) << PS4_3D_SRV_MSAA_SHIFT, src);
                binding.Format = is_signed ? PS4_3D_FMT_R32G32B32A32_SINT : PS4_3D_FMT_R32G32B32A32_UINT;
                binding.PitchBytes = 192 * 16;
                Ps4WddmBuildSrvDesc(0x5000000, &binding, dst);
                CHECK(Ps4Gfx7PrepareMsaaReadDescriptors(table, src, dst, samples, MAXULONG, samples - 1));
                CHECK(!Ps4Gfx7PrepareMsaaReadDescriptors(table, src, dst, samples, MAXULONG, MAXULONG));
            }
        }
    }
    puts("PASS: extended MSAA formats: gate, layout, clear, load, copy and resolve (4x/8x)");
}

static void TestOcclusionReductionRecord(void)
{
    PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_REDUCE_OCCLUSION, .Version = PS4_WDDM_3D_CMD_VERSION,
                         .CopyWidth = 16};
    const UINT src = FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress);
    const UINT dst = FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);
    ULONGLONG source_bytes, target_bytes;
    BOOLEAN write, dsv;
    ULONG table[PS4_3D_CS_TBL_SIZE / sizeof(ULONG)], words[96];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, src, &write, &dsv) && !write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, dst, &write, &dsv) && write && !dsv);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs.CodeAddress), &write, &dsv));
    CHECK(Ps4WddmOcclusionReduceSpans(16, &source_bytes, &target_bytes) &&
          source_bytes == 4096 && target_bytes == 12);
    CHECK(!Ps4WddmOcclusionReduceSpans(17, &source_bytes, &target_bytes));
    CHECK(Ps4WddmOcclusionReduceAddressesValid(16, 0x1000, 0x2000));
    CHECK(!Ps4WddmOcclusionReduceAddressesValid(16, 0x1000, 0x1ffc));
    CHECK(!Ps4WddmOcclusionReduceAddressesValid(1, 0x1004, 0x2000));
    CHECK(!Ps4WddmOcclusionReduceAddressesValid(1, 0, 0x2000));
    CHECK(!Ps4WddmOcclusionReduceAddressesValid(0, 0, (1ull << 48) - 8));
    cmd.CopyWidth = 0;
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, src, &write, &dsv));
    CHECK(Ps4WddmOcclusionReduceAddressesValid(0, 0, 0x2000));
    CHECK(!Ps4WddmOcclusionReduceAddressesValid(0, 0x1000, 0x2000));

    for (ULONG count = 0; count <= 16; count += 16)
    {
        const ULONG dispatch[] = {0xc0031502, 1, 1, 1, 5,
            0xc0004600, 0x407, 0xc0034300, 0x08c40000, 0xffffffff, 0, 10};
        ib.Pos = 0;
        memset(table, 0xff, sizeof(table));
        Ps4WddmEmitOcclusionReduction(&ib, 0x123434561000ull, count, count != 0,
            count ? 0x123400010000ull : 0, 0x123400020000ull, table, 0x123400030000ull);
        CHECK(!ib.Overflow && ib.Pos >= RTL_NUMBER_OF(dispatch));
        CHECK(ReadPm4Register(&ib, 0x76, 0x20c) == 0x34345610);
        CHECK(ReadPm4Register(&ib, 0x76, 0x246) == (count ? 0x10000 : 0));
        CHECK(ReadPm4Register(&ib, 0x76, 0x248) == (count ? 4096 : 0));
        CHECK(ReadPm4Register(&ib, 0x76, 0x24a) == (count ? 1 : 0));
        CHECK(table[0x88] == 0x20000 && table[0x89] == 0x1234 && table[0x8a] == 12);
        CHECK(!memcmp(words + ib.Pos - RTL_NUMBER_OF(dispatch), dispatch, sizeof(dispatch)));
    }
}

static void TestResolveReadback(void)
{
    const ULONG pixel = 0xff257bd3, guard = 0xa1e7fa14;
    ULONG image[16] = {
        pixel, pixel, pixel, guard,
        pixel, pixel, pixel, guard,
        pixel, pixel, pixel, guard,
        guard, guard, guard, guard,
    };
    const ULONG rect[4] = {1, 0, 3, 2};
    ULONG clipped[16] = {
        0, pixel, pixel, guard,
        0, pixel, pixel, guard,
        0, 0, 0, guard,
        guard, guard, guard, guard,
    };
    ULONG first_bad;

    CHECK(Ps4Gfx7ResolveProbeAddressConfigValid(0x12011003, 0x12011003, 0, 0));
    CHECK(Ps4Gfx7ResolveProbeAddressConfigValid(0x12011003, 0x10000000, 0x12010001, 0x10000000));
    CHECK(!Ps4Gfx7ResolveProbeAddressConfigValid(0x12011003, 0x10000000, 0x12011003, 0x12011003));
    CHECK(!Ps4Gfx7ResolveProbeAddressConfigValid(0x12011003, 0x10000000, 0x12010001, 0));
    CHECK(!Ps4Gfx7ResolveProbeAddressConfigValid(0x12011003, 0x10000001, 0x12010001, 0x10000000));
    CHECK(!Ps4Gfx7ResolveProbeAddressConfigValid(0x42011003, 0x10000000, 0x12010001, 0x10000000));
    CHECK(!Ps4Gfx7CheckResolvePixels(image, 4, 4, 3, 3, pixel, guard, &first_bad) && first_bad == MAXULONG);
    image[7] = pixel; /* Unmasked X overrun. */
    image[12] = pixel; /* Unmasked Y overrun. */
    CHECK(Ps4Gfx7CheckResolvePixels(image, 4, 4, 3, 3, pixel, guard, &first_bad) == 2 && first_bad == 7);
    image[2] = guard;  /* Missing store in the last active column. */
    CHECK(Ps4Gfx7CheckResolvePixels(image, 4, 4, 3, 3, pixel, guard, &first_bad) == 3 && first_bad == 2);
    CHECK(!Ps4Gfx7CheckResolveRect(clipped, 4, 4, 3, 3, pixel, guard, rect, &first_bad));
    clipped[0] = pixel;
    clipped[6] = 0;
    clipped[7] = pixel;
    CHECK(Ps4Gfx7CheckResolveRect(clipped, 4, 4, 3, 3, pixel, guard, rect, &first_bad) == 3 && !first_bad);
}

/* Single-lane interpreter for the resolve shader's loop. Image loads are
 * modeled as sample-indexed RGBA pixels; this does not model GPU tiling. */
static void RunResolveLoop(const ULONG *code, unsigned code_len, unsigned expected_count,
                           const float samples[8][4], float rgba[4])
{
    unsigned pc = 13, sample = 0, remaining = 0, reads = 0;
    BOOLEAN stored = FALSE, scc = FALSE;
    float v[12] = {0}, reciprocal = 0.0f;

    CHECK(code_len > pc && code[12] >> 16 == 0xBF88);
    unsigned empty_target = pc + (code[12] & 0xFFFF);
    CHECK(empty_target < code_len && code[empty_target] == 0xBF810000);

    for (unsigned step = 0; step < 192; ++step)
    {
        CHECK(pc < code_len);
        ULONG word = code[pc++];
        if (word == 0xBF810000)
        {
            CHECK(stored && reads == expected_count);
            return;
        }
        if ((word & 0xFFFFFF00) == 0xBE960300)
            remaining = (word & 0xFF) - 128;
        else if (word == 0xBE9703FF)
        {
            CHECK(pc < code_len);
            memcpy(&reciprocal, code + pc++, sizeof(reciprocal));
        }
        else if (word == 0xF0002F00)
        {
            CHECK(pc < code_len && code[pc++] == 0x00060800 && sample < expected_count);
            memcpy(v + 8, samples[sample], 4 * sizeof(float));
            ++reads;
        }
        else if (word == 0xF0202F00)
        {
            CHECK(pc < code_len && code[pc++] == 0x00080400 && !stored);
            memcpy(rgba, v + 4, 4 * sizeof(float));
            stored = TRUE;
        }
        else if (word >> 25 == 3 || word >> 25 == 8)
        {
            unsigned dst = (word >> 17) & 255, lhs = word & 511, rhs = (word >> 9) & 255;
            CHECK(dst >= 4 && dst <= 7 && rhs >= 4 && rhs <= 7);
            if (word >> 25 == 3)
            {
                CHECK(lhs >= 264 && lhs <= 267);
                v[dst] = v[lhs - 256] + v[rhs];
            }
            else
            {
                CHECK(lhs == 23);
                v[dst] = reciprocal * v[rhs];
            }
        }
        else if (word == 0x4A040481)
            ++sample;
        else if (word == 0x80968116)
        {
            scc = remaining == 0; /* s_sub_u32 sets SCC on borrow. */
            --remaining;
        }
        else if (word == 0xBF078016)
            scc = remaining != 0;
        else if (word >> 16 == 0xBF85)
        {
            if (scc)
            {
                int displacement = (int)(word & 0xFFFF);
                if (displacement >= 0x8000)
                    displacement -= 0x10000;
                CHECK((int)pc + displacement >= 0);
                pc = (unsigned)((int)pc + displacement);
            }
        }
        else
            CHECK(word == 0xBF8C0F70 || (word & 0xFE01FFFF) == 0x7E000280);
    }
    CHECK(FALSE);
}

static void TestResolveNonuniformSamples(void)
{
    float input[8][4] = {{0}}, actual[4];
    const ULONG packed[4] = {0xff030000, 0xff010303, 0xff000800, 0xff010203};
    const ULONG *dump = Ps4GcnCsMsaaSample;
    const ULONG *remap = Ps4GcnCsFmaskSample;
    const ULONG *array_remap = Ps4GcnCsFmaskArraySample;
    unsigned end = 13 + (dump[12] & 0xffff);

    CHECK(dump[12] >> 16 == 0xbf88 && end < RTL_NUMBER_OF(Ps4GcnCsMsaaSample) && dump[end] == 0xbf810000);
    CHECK(dump[13] == 0x7e040202); /* v2 = s2 (sample index). */
    CHECK(dump[14] == 0xf0002f00 && dump[15] == 0x00060400);
    CHECK(dump[17] == 0xf0202f00 && dump[18] == 0x00080400);
    CHECK(remap[12] >> 16 == 0xbf88);
    end = 13 + (remap[12] & 0xffff);
    CHECK(end < RTL_NUMBER_OF(Ps4GcnCsFmaskSample) && remap[end] == 0xbf810000);
    CHECK(remap[13] == 0xc0c40118 && remap[15] == 0xf0002100 && remap[16] == 0x00020300);
    CHECK(remap[19] == 0x34040482 && remap[20] == 0xd2900002 && remap[21] == 0x000e0503);
    CHECK(array_remap[12] >> 16 == 0xbf88);
    end = 13 + (array_remap[12] & 0xffff);
    CHECK(end == RTL_NUMBER_OF(Ps4GcnCsFmaskArraySample) - 1 && array_remap[end] == 0xbf810000);
    CHECK(array_remap[13] == 0xc0c40118 && array_remap[15] == 0x7e040203);
    CHECK(array_remap[16] == 0xf0007100 && array_remap[17] == 0x00020300);
    CHECK(array_remap[19] == 0x7e080202 && array_remap[20] == 0x34080882 &&
          array_remap[21] == 0xd2900003 && array_remap[22] == 0x02120903);
    CHECK(array_remap[23] == 0xf0007f00 && array_remap[24] == 0x00060400);
    CHECK(Ps4Gfx7ResolveMatchesAverage(0xff010302, packed, 4));
    CHECK(Ps4Gfx7ResolveMatchesAverage(0xff010301, packed, 4));
    CHECK(!Ps4Gfx7ResolveMatchesAverage(0xff010303, packed, 4));
    CHECK(!Ps4Gfx7ResolveMatchesAverage(0x40010302, packed, 4));
    const float expected[4] = {0.125f, 0.25f, 0.5f, 1.0f};
    for (unsigned i = 0; i < 8; ++i)
    {
        input[i][0] = (i & 3) == 3 ? 0.5f : 0;
        input[i][1] = (i & 1) ? 0.5f : 0;
        input[i][2] = (i & 2) ? 1.0f : 0;
        input[i][3] = 1.0f;
    }
    RunResolveLoop(Ps4GcnCsResolve4, RTL_NUMBER_OF(Ps4GcnCsResolve4), 4, input, actual);
    CHECK(!memcmp(actual, expected, sizeof(actual)));
    input[7][0] = 1.0f;
    RunResolveLoop(Ps4GcnCsResolve8, RTL_NUMBER_OF(Ps4GcnCsResolve8), 8, input, actual);
    CHECK(actual[0] == 0.1875f && !memcmp(actual + 1, expected + 1, 3 * sizeof(float)));
}

static void TestGeometryAndStreamOutputPackets(void)
{
    const PS4_GFX7_STAGE es = {0x123434567800ull, 0x123, 0x456};
    const PS4_GFX7_STAGE gs = {0x123434568000ull, 0x789, 0xabc};
    const PS4_GFX7_STAGE vs = {0x123434568100ull, 0x987, 0x654};
    const PS4_GFX7_STAGE bad = {0x123434568101ull, 0, 0};
    const PS4_GFX7_SO_BUFFER buffers[4] = {{256, 16, 0}, {0}, {512, 32, 3}, {128, 8, 0}};
    const ULONG offsets[] = {
        0xc0043400, 0x0180, 0, 0, 128, 0,
        0xc0043400, 0x0284, 0, 0, 0x34567800, 0x12,
        0xc0043400, 0x0387, 0x34567804, 0x12, 0, 0};
    const ULONG rings[] = {0xc0004600, 0x40f, 0xc0004600, 0x24,
        0xc0017900, 0x240, 0x120, 0xc0017900, 0x241, 0x240};
    const ULONG sync[] = {0xc0017900, 0x03f, 0, 0xc0004600, 0x1f,
        0xc0053c00, 3, 0xc03f, 0, 1, 1, 4};
    const ULONG draw_auto[] = {
        0xc0016900, 0x2ca, 32, 0xc0016900, 0x2cc, 12,
        0xc0044000, 0x00100001, 0x34567804, 0x12, 0xa2cb, 0,
        0xc0012d00, 0, 0x42};
    const ULONG round_trip[] = {
        0xc0026900, 0x2bc, 64, 4,
        0xc0043400, 0x0280, 0, 0, 8, 0,
        0xc0017900, 0x03f, 0, 0xc0004600, 0x1f,
        0xc0053c00, 3, 0xc03f, 0, 1, 1, 4,
        0xc0043400, 0x0287, 0x34567804, 0x12, 0, 0,
        0xc0043400, 0x0284, 0, 0, 0x34567800, 0x12,
        0xc0017900, 0x03f, 0, 0xc0004600, 0x1f,
        0xc0053c00, 3, 0xc03f, 0, 1, 1, 4,
        0xc0043400, 0x0287, 0x34567808, 0x12, 0, 0,
        0xc0043400, 0x0284, 0, 0, 0x34567804, 0x12,
        0xc0017900, 0x03f, 0, 0xc0004600, 0x1f,
        0xc0053c00, 3, 0xc03f, 0, 1, 1, 4,
        0xc0043400, 0x0287, 0x3456780c, 0x12, 0, 0,
        0xc0026900, 0x2bc, 0, 0};
    ULONG words[96];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(!Ps4Gfx7EmitGeometryState(&ib, &es, &gs, &bad, 8, 12, 256, 2, 2) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitGeometryState(&ib, &es, &gs, &vs, 8, 32, 1024, 2, 2) && !ib.Pos);
    CHECK(Ps4Gfx7EmitGeometryState(&ib, &es, &gs, &vs, 8, 12, 256, 2, 2));
    CHECK(ReadPm4Register(&ib, 0x76, 0x0c8) == 0x34345678);
    CHECK(ReadPm4Register(&ib, 0x76, 0x0c9) == 0x12);
    CHECK(ReadPm4Register(&ib, 0x76, 0x08a) == gs.Rsrc1);
    CHECK(ReadPm4Register(&ib, 0x76, 0x04b) == vs.Rsrc2);
    CHECK(ReadPm4Register(&ib, 0x69, 0x290) == 0x180023);
    for (ULONG offset = 0x298; offset <= 0x29a; ++offset)
        CHECK(ReadPm4Register(&ib, 0x69, offset) == 3072);
    CHECK(ReadPm4Register(&ib, 0x69, 0x29b) == 2);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2ab) == 8 && ReadPm4Register(&ib, 0x69, 0x2ac) == 3072);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2ce) == 256);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2d5) == 0xb0);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2d7) == 12 && !ReadPm4Register(&ib, 0x69, 0x2da));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2e4) == 9);

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitGeometryRingSizes(&ib, 0, 64) && !ib.Pos);
    CHECK(Ps4Gfx7EmitGeometryRingSizes(&ib, 0x120, 0x240));
    CHECK(ib.Pos == RTL_NUMBER_OF(rings) && !memcmp(words, rings, sizeof(rings)));

    {
        PS4_GFX7_POINT_GS_RINGS point;
        ULONG es_desc[4] = {0};
        const ULONGLONG base = 0x1200100000ULL, bytes = 0x80000ULL;
        CHECK(!Ps4Gfx7BuildPointGsRings(4, 8, 4, 2, base, bytes, &point));
        CHECK(!Ps4Gfx7BuildPointGsRings(2, 8, 4, 2, base + 256, bytes, &point));
        CHECK(!Ps4Gfx7BuildPointGsRings(2, 8, 4, 2, base, bytes - 1, &point));
        CHECK(!Ps4Gfx7BuildPointGsRings(2, 8, 4, 2, (1ULL << 40) - bytes, bytes + 1, &point));
        CHECK(Ps4Gfx7BuildPointGsRings(2, 8, 4, 2, base, bytes, &point));
        CHECK(point.EsGsBytes == 0x40000 && point.GsVsBytes == 0x40000);
        CHECK(point.EsGsRead[0] == 0x00100000 && point.GsVsRead[0] == 0x00140000 &&
              point.EsGsRead[1] == 0x12 && point.GsVsRead[1] == 0x12);
        CHECK(point.EsGsWrite[1] == 0x80000012 && point.GsVsWrite[1] == 0x80200012);
        CHECK(point.EsGsWrite[2] == 0x40000 && point.GsVsWrite[2] == 64);
        CHECK((point.EsGsRead[3] ^ point.EsGsWrite[3]) == 0x00e80000 &&
              (point.GsVsRead[3] ^ point.GsVsWrite[3]) == 0x00a80000);
        ib.Pos = 0;
        CHECK(Ps4Gfx7EmitGeometryRingSizes(&ib, point.EsGsBytes / 256, point.GsVsBytes / 256));
        CHECK(ReadPm4Register(&ib, 0x79, 0x240) == 0x400 && ReadPm4Register(&ib, 0x79, 0x241) == 0x400);
        ib.Pos = 0;
        CHECK(!Ps4Gfx7EmitPointGsPipeline(&ib, &bad, &gs, &vs, 8, 4, 2, 0, base, bytes, es_desc) &&
              !ib.Pos && !es_desc[0]);
        CHECK(Ps4Gfx7EmitPointGsPipeline(&ib, &es, &gs, &vs, 8, 4, 2, 0, base, bytes, es_desc));
        CHECK(!memcmp(es_desc, point.EsGsWrite, sizeof(es_desc)));
        CHECK(ReadPm4Register(&ib, 0x69, 0x2e4) == 5);
        CHECK(ReadPm4Register(&ib, 0x69, 0x29b) == 0);
        for (ULONG i = 0; i < 4; ++i)
        {
            CHECK(ReadPm4Register(&ib, 0x76, 0x08c + i) == point.EsGsRead[i]);
            CHECK(ReadPm4Register(&ib, 0x76, 0x090 + i) == point.GsVsWrite[i]);
            CHECK(ReadPm4Register(&ib, 0x76, 0x04c + i) == point.GsVsRead[i]);
        }
        ib.Pos = 0;
        CHECK(Ps4Gfx7EmitPointGsPipeline(&ib, &es, &gs, &vs, 8, 4, 2, 2, base, bytes, es_desc));
        CHECK(ReadPm4Register(&ib, 0x69, 0x29b) == 2);
        CHECK(Ps4Gfx7PointGsRingSizes(2, 128, 128, 8, &point.EsGsBytes, &point.GsVsBytes));
        CHECK(point.GsVsBytes == 0x02000000);
        CHECK(Ps4Gfx7PointGsRingSizes(2, 4, 1, 1024, &point.EsGsBytes, &point.GsVsBytes));
        CHECK(point.GsVsBytes == 0x02000000);
        CHECK(!Ps4Gfx7PointGsRingSizes(2, 4, 128, 9, &point.EsGsBytes, &point.GsVsBytes));
        CHECK(!Ps4Gfx7PointGsRingSizes(2, 4, 1, 1025, &point.EsGsBytes, &point.GsVsBytes));
        CHECK(Ps4Gfx7GeometryGsRingSizes(2, 2, 8, 4, 2,
                                         &point.EsGsBytes, &point.GsVsBytes));
        CHECK(point.EsGsBytes == 0x80000 && point.GsVsBytes == 0x40000);
        CHECK(Ps4Gfx7GeometryGsRingSizes(2, 3, 8, 4, 2,
                                         &point.EsGsBytes, &point.GsVsBytes));
        CHECK(point.EsGsBytes == 0xc0000 && point.GsVsBytes == 0x40000);
        ib.Pos = 0;
        CHECK(Ps4Gfx7EmitGeometryGsPipeline(&ib, &es, &gs, &vs, 2, 8, 4, 2, 3,
                                           0, base, 0xc0000, 0, 0, es_desc));
        CHECK(ReadPm4Register(&ib, 0x79, 0x240) == 0x800 &&
              ReadPm4Register(&ib, 0x79, 0x241) == 0x400 &&
              ReadPm4Register(&ib, 0x69, 0x2e4) == ((3UL << 2) | 1UL));
        /* Streams of 2, 0, 3 and 1 DWORDs with stream output in the copy VS. */
        PS4_GFX7_STAGE so_vs = vs;
        so_vs.Rsrc2 = 6 << 1 | 0x1f00;
        ib.Pos = 0;
        CHECK(!Ps4Gfx7EmitGeometryGsPipeline(&ib, &es, &gs, &so_vs, 1, 8, 0x01030002, 4, 1,
                                            0, base, 0x400000, 0, 0, es_desc) && !ib.Pos);
        CHECK(Ps4Gfx7EmitGeometryGsPipeline(&ib, &es, &gs, &so_vs, 1, 8, 0x01030002, 4, 1,
                                           0, base, 0x400000, 0, 0x1234567800ull, es_desc));
        CHECK(ReadPm4Register(&ib, 0x69, 0x298) == 8 && ReadPm4Register(&ib, 0x69, 0x299) == 8 &&
              ReadPm4Register(&ib, 0x69, 0x29a) == 20 && ReadPm4Register(&ib, 0x69, 0x2ac) == 24);
        CHECK(ReadPm4Register(&ib, 0x69, 0x2d7) == 2 && !ReadPm4Register(&ib, 0x69, 0x2d8) &&
              ReadPm4Register(&ib, 0x69, 0x2d9) == 3 && ReadPm4Register(&ib, 0x69, 0x2da) == 1);
        CHECK(ReadPm4Register(&ib, 0x76, 0x050) == 0x34567800 && ReadPm4Register(&ib, 0x76, 0x051) == 0x12);
        CHECK((ReadPm4Register(&ib, 0x76, 0x091) >> 16) == (0x8000 | 32));
    }

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitStreamOutputState(&ib, buffers, 3) && !ib.Pos);
    CHECK(Ps4Gfx7EmitStreamOutputState(&ib, buffers, 8));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2b4) == 256 && ReadPm4Register(&ib, 0x69, 0x2b5) == 16);
    CHECK(!ReadPm4Register(&ib, 0x69, 0x2b8) && !ReadPm4Register(&ib, 0x69, 0x2b9));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2bc) == 512 && ReadPm4Register(&ib, 0x69, 0x2bd) == 32);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2e5) == 0x80000809);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2e6) == 0x4009);

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitStreamOutputOffset(&ib, 4, 0, 0, FALSE) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitStreamOutputOffset(&ib, 1, 0, 1ull << 40, TRUE) && !ib.Pos);
    CHECK(Ps4Gfx7EmitStreamOutputSync(&ib));
    CHECK(Ps4Gfx7EmitStreamOutputOffset(&ib, 1, 128, 0, FALSE));
    CHECK(Ps4Gfx7EmitStreamOutputOffset(&ib, 2, 0, 0x1234567800ull, FALSE));
    CHECK(Ps4Gfx7EmitStreamOutputOffset(&ib, 3, 0, 0x1234567804ull, TRUE));
    CHECK(ib.Pos == RTL_NUMBER_OF(sync) + RTL_NUMBER_OF(offsets));
    CHECK(!memcmp(words, sync, sizeof(sync)) && !memcmp(words + RTL_NUMBER_OF(sync), offsets, sizeof(offsets)));

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitDrawAuto(&ib, 0x1234567801ull, 32, 12) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitDrawAuto(&ib, 0x1234567804ull, 32, 512) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitDrawAuto(&ib, 0x1234567804ull, 32, 10) && !ib.Pos);
    CHECK(Ps4Gfx7EmitDrawAuto(&ib, 0x1234567804ull, 32, 12));
    CHECK(ib.Pos == RTL_NUMBER_OF(draw_auto) && !memcmp(words, draw_auto, sizeof(draw_auto)));

    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitStreamOutputCounterProbe(&ib, 2, 0x1234567800ull, 8));
    CHECK(ib.Pos == RTL_NUMBER_OF(sync) + RTL_NUMBER_OF(round_trip));
    CHECK(!memcmp(words, sync, sizeof(sync)) &&
          !memcmp(words + RTL_NUMBER_OF(sync), round_trip, sizeof(round_trip)));

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitStreamOutputCounterProbe(&ib, 2, (1ull << 40) - 12, 8) && !ib.Pos);
    CHECK(Ps4Gfx7EmitStreamOutputCounterProbe(&ib, 2, (1ull << 40) - 16, 8));
    CHECK(ib.Pos == RTL_NUMBER_OF(sync) + RTL_NUMBER_OF(round_trip));
}

static void TestV8StreamOutput(void)
{
    PS4_WDDM_3D_CMD cmd = {0};
    PS4_WDDM_3D_ADDRS addrs = {0};
    BOOLEAN write, dsv;
    ULONG count, words[96];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_SO;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Vs.CodeSizeBytes = 224;
    cmd.Vs.PgmRsrc2 = 0x1120;
    cmd.Topology = PS4_3D_TOPO_POINTLIST;
    cmd.VertexOrIndexCount = 3;
    cmd.InstanceCount = 1;
    cmd.So.BufferBytes = 96;
    cmd.So.StrideBytes = 16;
    cmd.So.OffsetBytes = 8;
    CHECK(sizeof(cmd) == 4376 && PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4WddmValidSoDraw(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_SO_BUFFER_PATCH_OFFSET, &write, &dsv) && write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_SO_CURSOR_PATCH_OFFSET, &write, &dsv) && write && !dsv);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, So.StrideBytes), &write, &dsv));
    cmd.So.BufferAddress = 0x11000;
    cmd.So.CursorAddress = 0x12000;
    CHECK(Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    CHECK(addrs.SoBuffers[0] == 0x21000 && addrs.SoCursors[0] == 0x22000);
    cmd.So.CursorAddress = cmd.So.BufferAddress + 4;
    CHECK(!Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.So.BufferAddress && !cmd.So.CursorAddress && cmd.So.StrideBytes == 16);
    CHECK(!Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    cmd.So.OffsetBytes = MAXULONG;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    {
        PS4_WDDM_3D_ADDRS target = addrs;
        target.SoBuffers[0] = 0x50000;
        target.SoCursors[0] = 0x51000;
        CHECK(Ps4Gfx3dHasSoTarget(&target));
        target.SoCursors[0] = 0;
        CHECK(!Ps4Gfx3dHasSoTarget(&target));
    }
    cmd.So.OffsetBytes = 6;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));

    CHECK(Ps4Gfx7EmitVsSoDraw(&ib, 3, 24, 4, 2, 0, addrs.SoCursors[0]));
    CHECK(words[33] == 0x80 && words[36] == 2 && words[57] == 0x22000);
    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitVsSoDraw(&ib, 2, 24, 4, 0, addrs.SoCursors[0], addrs.SoCursors[0]));
    CHECK(words[33] == 0x84 && words[36] == 0x22000 && words[57] == 0x22000);
    CHECK(Ps4WddmSoVertexCount(56, 8, 96, 16, &count) && count == 3);
    CHECK(!Ps4WddmSoVertexCount(55, 8, 96, 16, &count) && count == 3);
    CHECK(!Ps4WddmSoVertexCount(104, 8, 96, 16, &count) && count == 3);
}

static void TestV13StreamOutput(void)
{
    PS4_WDDM_3D_CMD cmd = {0};
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_GFX7_SO_BUFFER buffers[4] = {{64, 4, 0}, {96, 8, 0}, {0}, {48, 12, 0}};
    ULONG starts[4] = {2, 0, 0, 4};
    ULONGLONG restores[4] = {0, 0x13000, 0, 0};
    ULONGLONG saves[4] = {0x12000, 0x13000, 0, 0x15000};
    BOOLEAN write, dsv;
    ULONG words[160];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_SO_SLOTS;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Vs.CodeSizeBytes = 320;
    cmd.Vs.PgmRsrc2 = 0x1f20;
    cmd.Topology = PS4_3D_TOPO_POINTLIST;
    cmd.VertexOrIndexCount = 3;
    cmd.InstanceCount = 1;
    for (ULONG i = 0; i < 4; ++i)
    {
        if (!buffers[i].SizeDwords)
            continue;
        cmd.SoSlots[i].Enabled = 1;
        cmd.SoSlots[i].BufferBytes = buffers[i].SizeDwords * 4;
        cmd.SoSlots[i].StrideBytes = buffers[i].StrideDwords * 4;
        cmd.SoSlots[i].OffsetBytes = i == 1 ? PS4_3D_SO_APPEND : starts[i] * 4;
        cmd.SoSlots[i].BufferAddress = 0x10000 + (i == 3 ? 2 : i) * 0x1000;
        cmd.SoSlots[i].CursorAddress = 0x13000 + i * 0x400;
    }
    CHECK(sizeof(cmd) == 4376 && PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) &&
          Ps4WddmValidSoDraw(&cmd) && Ps4WddmSoHasAppend(&cmd));
    for (ULONG i = 0; i < 4; ++i)
        if (cmd.SoSlots[i].Enabled)
        {
            CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i),
                                        &write, &dsv) && write && !dsv);
            CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_SO_SLOTS_CURSOR_PATCH_OFFSET(i),
                                        &write, &dsv) && write && !dsv);
        }
        else
            CHECK(!Ps4IsValid3dPatchSlot(&cmd, PS4_3D_SO_SLOTS_BUFFER_PATCH_OFFSET(i),
                                         &write, &dsv));
    cmd.SoSlots[0].CursorAddress = cmd.SoSlots[0].BufferAddress;
    CHECK(!Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    cmd.SoSlots[0].CursorAddress = 0x13000;
    cmd.SoSlots[1].CursorAddress = 0x13400;
    cmd.SoSlots[3].CursorAddress = 0x13800;
    CHECK(Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    CHECK(addrs.SoBuffers[0] == 0x20000 && addrs.SoBuffers[1] == 0x21000 &&
          !addrs.SoBuffers[2] && addrs.SoCursors[3] == 0x23800);
    CHECK(Ps4WddmRangesOverlap(addrs.SoBuffers[0], cmd.SoSlots[0].BufferBytes,
                               addrs.SoBuffers[0] + 64, 16));
    CHECK(!Ps4WddmRangesOverlap(addrs.SoBuffers[0], 16,
                                addrs.SoBuffers[0] + 16, 16));
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.SoSlots[0].BufferAddress && !cmd.SoSlots[3].CursorAddress &&
          cmd.SoSlots[1].StrideBytes == 32);
    CHECK(Ps4Gfx7EmitVsSoSlotsDraw(&ib, 3, buffers, starts, restores, saves));
    CHECK(ReadPm4RegisterOccurrence(&ib, 0x69, 0x2b4, 1) == 64 &&
          ReadPm4RegisterOccurrence(&ib, 0x69, 0x2b8, 1) == 96 &&
          ReadPm4RegisterOccurrence(&ib, 0x69, 0x2c0, 1) == 48);
    CHECK(ReadPm4RegisterOccurrence(&ib, 0x69, 0x2e6, 1) == 0xb);
    cmd.SoSlots[1].OffsetBytes = 6;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
}

static void TestV15AndDrawAutoRecords(void)
{
    PS4_WDDM_3D_CMD cmd = {0};
    PS4_WDDM_3D_ADDRS addrs = {0};
    BOOLEAN write, dsv;
    ULONG es, gs, ring;
    ULONGLONG patch_span;
    UINT i;

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GS_SO;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Vs.CodeSizeBytes = 320;
    cmd.Vs.PgmRsrc2 = 0x1f20;
    cmd.Topology = PS4_3D_TOPO_LINESTRIP;
    cmd.VertexOrIndexCount = 6;
    cmd.InstanceCount = 2;
    cmd.DrawFlags = PS4_3D_DRAW_VS_INSTANCED;
    cmd.GsSo.RasterizedStream = UINT32_MAX;
    for (i = 0; i < 4; ++i)
    {
        cmd.GsSo.Targets[i].Enabled = 1;
        cmd.GsSo.Targets[i].BufferBytes = 256;
        cmd.GsSo.Targets[i].StrideBytes = 16;
        cmd.GsSo.Targets[i].OffsetBytes = i == 1 ? PS4_3D_SO_APPEND : 0;
        cmd.GsSo.Targets[i].BufferAddress = 0x10000 + i * 0x400;
        cmd.GsSo.Targets[i].CursorAddress = 0x13000 + i * 0x400;
        cmd.GsSo.Streams[i] = i;
    }
    CHECK(sizeof(cmd) == 4376 && PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(Ps4WddmValidSoDraw(&cmd) && Ps4WddmSoHasAppend(&cmd));
    CHECK(Ps4WddmTranslateSo(FixtureDma, &cmd, &addrs));
    CHECK(!Ps4WddmSoNeedsGsProbe(&cmd));
    cmd.VertexOrIndexCount = cmd.InstanceCount = 0;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_INDIRECT;
    cmd.IndirectBufferByteSize = 16;
    CHECK(Ps4WddmValidSoDrawShape(&cmd, FALSE) && !Ps4WddmValidSoDraw(&cmd));
    cmd.IndirectBufferAddress = 0x15000;
    CHECK(Ps4WddmValidSoDraw(&cmd) && Ps4WddmSoNeedsGsProbe(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_INDEXED;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.IndirectBufferByteSize = 20;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    cmd.DrawFlags = PS4_3D_DRAW_VS_INSTANCED;
    cmd.IndirectBufferAddress = 0;
    cmd.IndirectBufferByteSize = 0;
    cmd.VertexOrIndexCount = 6;
    cmd.InstanceCount = 2;
    {
        PS4_GFX7_SO_BUFFER buffers[4] = {
            {64, 4, 0}, {64, 4, 1}, {64, 4, 2}, {64, 4, 3}};
        ULONG starts[4] = {0};
        ULONGLONG restores[4] = {0}, saves[4] = {0};
        ULONG words[160] = {0};
        PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
        for (i = 0; i < 4; ++i)
            saves[i] = 0x30000 + i * 4;
        CHECK(Ps4Gfx7EmitStreamOutputBegin(&ib, buffers, starts, restores, 4));
        CHECK(Ps4Gfx7EmitStreamOutputEnd(&ib, buffers, saves));
        CHECK(ReadPm4RegisterOccurrence(&ib, 0x69, 0x2e5, 1) == 0x8000040f);
        CHECK(ReadPm4RegisterOccurrence(&ib, 0x69, 0x2e6, 1) == 0x8421);
    }
    for (i = 0; i < 4; ++i)
    {
        CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(i), &write, &dsv) &&
              write && !dsv);
        CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_GS_SO_CURSOR_PATCH_OFFSET(i), &write, &dsv) &&
              write && !dsv);
    }
    CHECK(Ps4WddmSoPatchSpan(
                &cmd, PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(0), 0, &patch_span) &&
          patch_span == 256);
    {
        ULONG words[40] = {0};
        PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

        cmd.DrawFlags |= PS4_3D_DRAW_SO_STATS;
        CHECK(Ps4WddmValidSoDraw(&cmd));
        cmd.DrawFlags &= ~PS4_3D_DRAW_SO_STATS;
        cmd.GsSo.Targets[2].Enabled = 0; /* Streams 0, 1 and 3 keep a buffer. */
        Ps4WddmEmitSoStats(&ib, &cmd, 0x123400000000ull, FALSE, TRUE);
        CHECK(!ib.Overflow && ib.Pos == 14 && words[1] == PM4_EVENT_PIPELINESTAT_START);
        CHECK(words[3] == 0x320 && words[4] == 0 && words[5] == 0x1234 &&
              words[7] == 0x301 && words[8] == 16 && words[11] == 0x303 && words[12] == 48);
        ib.Pos = 0;
        Ps4WddmEmitSoStats(&ib, &cmd, 0x123400000000ull, FALSE, FALSE);
        CHECK(ib.Pos == 14 && words[1] == 0x320 && words[2] == 64 && words[10] == 112 &&
              words[13] == PM4_EVENT_PIPELINESTAT_STOP);
        /* The pipeline statistics around them start and stop the same counters. */
        for (i = 0; i < 2; ++i)
        {
            ib.Pos = 0;
            Ps4WddmEmitSoStats(&ib, &cmd, 0x123400000000ull, TRUE, i == 0);
            CHECK(ib.Pos == 12 && words[1] == 0x320 && words[2] == i * 64 && words[10] == 48 + i * 64);
        }
        cmd.GsSo.Targets[2].Enabled = 1;
        cmd.DrawFlags |= PS4_3D_DRAW_OCCLUSION; /* Only pixels have depth samples. */
        CHECK(!Ps4WddmValidSoDraw(&cmd));
        cmd.DrawFlags &= ~PS4_3D_DRAW_OCCLUSION;
    }
    cmd.GsSo.RasterizedStream = 2;
    cmd.Ps.CodeSizeBytes = 128;
    cmd.RtvAddress = 0x40000;
    cmd.DsvAddress = 0x41000;
    cmd.Ps.CodeAddress = 0x42000;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    Ps4WddmVbMutable(&cmd, PS4_3D_MAX_WDDM_VBS - 1)->ByteSize = 512;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_OCCLUSION;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_SO_STATS; /* Both use DstAddress. */
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.DrawFlags &= ~(PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_SO_STATS);
    CHECK(Ps4WddmGsSoRasterizes(&cmd) && Ps4Gfx3dHasSoTarget(&addrs));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress),
                                &write, &dsv) && write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, DsvAddress),
                                &write, &dsv) && write && dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, Ps.CodeAddress),
                                &write, &dsv) && !write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(
              &cmd, PS4_3D_VB_PATCH_OFFSET(PS4_3D_MAX_WDDM_VBS - 1) +
                    FIELD_OFFSET(PS4_3D_BUFFER_BINDING, Address),
              &write, &dsv) && !write && !dsv);
    cmd.GsSo.Targets[2].Enabled = 0;
    cmd.GsSo.Targets[2].BufferBytes = cmd.GsSo.Targets[2].StrideBytes =
        cmd.GsSo.Targets[2].OffsetBytes = 0;
    cmd.GsSo.Targets[2].BufferAddress = cmd.GsSo.Targets[2].CursorAddress = 0;
    cmd.GsSo.Streams[2] = 0;
    CHECK(Ps4WddmValidSoDraw(&cmd)); /* The rasterized stream needs no buffer. */
    cmd.GsSo.Targets[2].Enabled = 1;
    cmd.GsSo.Targets[2].BufferBytes = 256;
    cmd.GsSo.Targets[2].StrideBytes = 16;
    cmd.GsSo.Targets[2].BufferAddress = 0x10800;
    cmd.GsSo.Targets[2].CursorAddress = 0x13800;
    cmd.GsSo.Streams[2] = 2;
    cmd.GsSo.RasterizedStream = UINT32_MAX;
    cmd.Ps.CodeSizeBytes = 0;
    CHECK(!Ps4IsValid3dPatchSlot(
              &cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, RtvAddress), &write, &dsv));
    cmd.GsSo.GeometryPresent = 1;
    cmd.GsSo.Geometry.Gs.CodeAddress = 0x20000;
    cmd.GsSo.Geometry.Gs.CodeSizeBytes = 256;
    cmd.GsSo.Geometry.GsCopyVs.CodeAddress = 0x21000;
    cmd.GsSo.Geometry.GsCopyVs.CodeSizeBytes = 128;
    cmd.GsSo.Geometry.RingAddress = 0x22000;
    cmd.GsSo.Geometry.EsItemDwords = 8;
    cmd.GsSo.Geometry.GsVertexDwords = 4;
    cmd.GsSo.Geometry.MaxVertices = 2;
    cmd.GsSo.Geometry.InputVertices = 2;
    cmd.GsSo.Geometry.Instances = 1;
    CHECK(Ps4WddmGeometryGsRingSizes(2, 8, 4, 2, &es, &gs, &ring));
    cmd.GsSo.Geometry.RingBytes = ring;
    CHECK(!Ps4WddmValidSoDraw(&cmd)); /* The copy VS must stream out. */
    cmd.GsSo.Geometry.GsCopyVs.PgmRsrc2 = 6 << 1;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.GsSo.Geometry.GsCopyVs.PgmRsrc2 = 6 << 1 | 0x1f00;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    cmd.GsSo.Geometry.GsVertexDwords = 0x01020304;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    CHECK(Ps4WddmGeometryGsRingSizes(2, 8, 0x01020304, 2, &es, &gs, &ring) && gs == 20 * 32768);
    CHECK(!Ps4WddmGeometryGsRingSizes(2, 8, 0x01020381, 2, &es, &gs, &ring));
    CHECK(!Ps4WddmGeometryGsRingSizes(2, 8, 0x80808080, 8, &es, &gs, &ring));
    CHECK(Ps4WddmGeometryGsRingSizes(2, 8, 0x01020304, 2, &es, &gs, &ring));
    cmd.GsSo.Geometry.RingBytes = ring;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd,
          FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress), &write, &dsv));
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.GsSo.Targets[0].BufferAddress &&
          !cmd.GsSo.Geometry.Gs.CodeAddress && !cmd.GsSo.Geometry.RingAddress);
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    CHECK(Ps4WddmValidSoDrawShape(&cmd, FALSE));
    CHECK(Ps4WddmSoPatchSpan(
              &cmd, PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(0), 0, &patch_span) &&
          patch_span == 256);
    CHECK(Ps4WddmSoPatchSpan(
              &cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.Gs.CodeAddress),
              0, &patch_span) && patch_span == 256);
    CHECK(Ps4WddmSoPatchSpan(
              &cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, GsSo.Geometry.RingAddress),
              0, &patch_span) && patch_span == ring);

    RtlZeroMemory(&cmd, sizeof(cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Vs.CodeSizeBytes = 256;
    cmd.Vbs[0].Address = 0x10000;
    cmd.Vbs[0].ByteSize = 480;
    cmd.Vbs[0].Stride = 16;
    cmd.Topology = PS4_3D_TOPO_TRISTRIP;
    cmd.InstanceCount = 1;
    cmd.DrawAuto.CursorAddress = 0x18000;
    cmd.DrawAuto.BufferBytes = 512;
    cmd.DrawAuto.StrideBytes = 16;
    cmd.DrawAuto.OffsetBytes = 32;
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && Ps4WddmValidDrawAuto(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET,
                                &write, &dsv) && !write && !dsv);
    CHECK(Ps4WddmSoPatchSpan(
              &cmd, PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET, 0, &patch_span) &&
          patch_span == sizeof(ULONG));
    cmd.DrawAuto.OffsetBytes = 33;
    CHECK(!Ps4WddmValidDrawAuto(&cmd));
    cmd.DrawAuto.OffsetBytes = 0;
    CHECK(!Ps4WddmValidDrawAuto(&cmd));
    cmd.DrawAuto.OffsetBytes = 32;
    cmd.Vbs[0].Stride = cmd.DrawAuto.StrideBytes = 508;
    CHECK(Ps4WddmValidDrawAuto(&cmd));
    cmd.Vbs[0].Stride = cmd.DrawAuto.StrideBytes = 512;
    CHECK(!Ps4WddmValidDrawAuto(&cmd));
    cmd.Vbs[0].Stride = cmd.DrawAuto.StrideBytes = 16;
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.DrawAuto.CursorAddress && cmd.DrawAuto.StrideBytes == 16);
    CHECK(!Ps4WddmValidDrawAuto(&cmd));
    CHECK(Ps4WddmValidDrawAutoShape(&cmd, FALSE));
    CHECK(Ps4WddmSoPatchSpan(
              &cmd, PS4_3D_DRAW_AUTO_CURSOR_PATCH_OFFSET, 0, &patch_span) &&
          patch_span == sizeof(ULONG));
}

static void TestVsStreamOutputProbePackets(void)
{
    const ULONGLONG cursor = 0x1234567840ull;
    ULONG words[96];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    const ULONG expected[] = {
        0xc0043400, 0x80, 0, 0, 2, 0,
        0xc0012d00, 3, 2, 0xc0004600, 0x40f,
        0xc0017900, 0x03f, 0, 0xc0004600, 0x1f,
        0xc0053c00, 3, 0xc03f, 0, 1, 1, 4,
        0xc0043400, 0x87, 0x34567840, 0x12, 0, 0,
    };

    CHECK(!Ps4Gfx7EmitVsSoProbeDraw(&ib, 0, 16, 1, 0, cursor) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitVsSoProbeDraw(&ib, 2, 16, 1, cursor, cursor) && !ib.Pos);
    CHECK(Ps4Gfx7EmitVsSoProbeDraw(&ib, 3, 16, 1, 0, cursor));
    CHECK(ib.Pos == 81 && !memcmp(words + 32, expected, sizeof(expected)));
    CHECK(words[14] == 16 && words[15] == 1);
    CHECK(words[30] == 0x80000001 && words[31] == 1);
    CHECK(words[63] == 0 && words[64] == 0);
    CHECK(words[79] == 0x80000100 && words[80] == 0);

    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitVsSoProbeDraw(&ib, 2, 16, 1, cursor, cursor + 4));
    CHECK(ib.Pos == 81 && words[33] == 0x84 && words[36] == 0x34567840 && words[37] == 0x12);
    CHECK(words[39] == 2 && words[57] == 0x34567844 && words[58] == 0x12);

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitVsSoProbeDraw(&ib, 6, 24, 4, 0, cursor) && !ib.Pos);
    CHECK(Ps4Gfx7EmitVsSoProbeDraw(&ib, 3, PS4_VS_SO_DXBC_BUFFER_DWORDS,
                                  PS4_VS_SO_DXBC_STRIDE_DWORDS, 0, cursor));
    CHECK(ib.Pos == 81 && words[14] == 24 && words[15] == 4);
    CHECK(words[36] == 2 && words[39] == 3);

    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitVsSoProbeDraw(&ib, 2, PS4_VS_SO_DXBC_BUFFER_DWORDS,
                                  PS4_VS_SO_DXBC_STRIDE_DWORDS, cursor, cursor + 4));
    CHECK(ib.Pos == 81 && words[14] == 24 && words[15] == 4);
    CHECK(words[33] == 0x84 && words[36] == 0x34567840 && words[39] == 2);
}

static void TestDrawAutoZpass(void)
{
    PS4_3D_OCCLUSION_RESULT counters = {0};
    const ULONGLONG valid = PS4_3D_OCCLUSION_VALID;
    ULONGLONG samples = 123;

    CHECK(!Ps4Gfx7ReadZpassCount(&counters, &samples) && samples == 123);
    counters.Counters[0][0] = counters.Counters[0][1] = valid | 7;
    CHECK(Ps4Gfx7ReadZpassCount(&counters, &samples) && samples == 0);
    counters.Counters[0][1] = valid | 70;
    counters.Counters[15][0] = UINT64_MAX;
    counters.Counters[15][1] = valid;
    CHECK(Ps4Gfx7ReadZpassCount(&counters, &samples) && samples == 64);
    counters.Counters[15][1] = 0;
    CHECK(!Ps4Gfx7ReadZpassCount(&counters, &samples) && samples == 64);
}

static void TestTessellationPackets(void)
{
    const PS4_GFX7_STAGE ls = {0x123434567800ull, 1, 2};
    const PS4_GFX7_STAGE hs = {0x123434567900ull, 3, 4};
    const PS4_GFX7_STAGE ds = {0x123434567a00ull, 5, 6};
    const ULONG triangle[] = {
        0xc0027600, 0x148, 0x34345678, 0x12, /* LS program */
        0xc0017600, 0x14b, 2,                /* CIK RSRC2_LS workaround */
        0xc0027600, 0x14a, 1, 2,             /* RSRC1_LS then RSRC2_LS */
        0xc0047600, 0x108, 0x34345679, 0x12, 3, 4, /* HS */
        0xc0047600, 0x048, 0x3434567a, 0x12, 5, 6, /* DS as VS */
        0xc0017900, 0x10000242, 9,           /* indexed DI_PT_PATCH */
        0xc0026900, 0x286, 0x42800000, 0x3f800000,
        0xc0016900, 0x200002d6, 0xc301,     /* index 2, one patch, 3 in / 3 out */
        0xc0016900, 0x2db, 0x41,             /* triangle, integer, CW */
        0xc0016900, 0x2d5, 0x145,            /* LS + dynamic HS + DS as VS */
    };
    const ULONG rings[] = {0xc0004600, 0x40f, 0xc0004600, 0x24, 0xc0017900, 0x24e, 0x2000,
        0xc0017900, 0x24f, 0x405, 0xc0017900, 0x250, 0x3456789a};
    ULONG words[48];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(!Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 32, 0, 4, 2, 3, 3, FALSE) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 32, 3, 4, 0, 3, 3, FALSE) && !ib.Pos);
    CHECK(Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 1, 3, 3, 1, 0, 2, FALSE));
    CHECK(ib.Pos == RTL_NUMBER_OF(triangle) && !memcmp(words, triangle, sizeof(triangle)));

    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 32, 3, 4, 2, 3, 3, FALSE));
    CHECK(ReadPm4Register(&ib, 0x76, 0x14a) == ls.Rsrc1);
    CHECK(ReadPm4Register(&ib, 0x76, 0x10b) == hs.Rsrc2);
    CHECK(ReadPm4Register(&ib, 0x76, 0x048) == 0x3434567a);
    CHECK(ReadPm4Register(&ib, 0x79, 0x10000242) == 9);
    CHECK(ReadPm4Register(&ib, 0x69, 0x286) == 0x42800000 && ReadPm4Register(&ib, 0x69, 0x287) == 0x3f800000);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2d5) == 0x145);
    CHECK(ReadPm4Register(&ib, 0x69, 0x200002d6) == 0x10320);
    CHECK(ReadPm4Register(&ib, 0x69, 0x2db) == 0x6e);

    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 7, 2, 2, 0, 1, 0, FALSE));
    CHECK(ReadPm4Register(&ib, 0x69, 0x200002d6) == (7 | (2UL << 8) | (2UL << 14)));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2db) == 4);
    /* The DS as ES: LS, HS, ES_STAGE_DS, GS, VS_STAGE_COPY_SHADER and DYNAMIC_HS. */
    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 7, 2, 2, 0, 1, 0, TRUE));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2d5) == 0x1ad);
    CHECK(ReadPm4Register(&ib, 0x76, 0x0c8) == 0x3434567a && ReadPm4Register(&ib, 0x76, 0x0cb) == ds.Rsrc2);
    CHECK(ib.Pos == RTL_NUMBER_OF(triangle)); /* No write of the VS, which is the copy shader. */
    ib.Pos = 0;
    CHECK(Ps4Gfx7EmitTessellationState(&ib, &ls, &hs, &ds, 5, 4, 4, 2, 3, 3, FALSE));
    CHECK(ReadPm4Register(&ib, 0x69, 0x200002d6) == (5 | (4UL << 8) | (4UL << 14)));
    CHECK(ReadPm4Register(&ib, 0x69, 0x2db) == 0x6e);

    ib.Pos = 0;
    CHECK(!Ps4Gfx7EmitTessellationRings(&ib, 0x3456789a02ull, 0x2000, 0) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitTessellationRings(&ib, (1ull << 40) - 256, 65, 0) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitTessellationRings(&ib, 0x3456789a00ull, 0x10000, 0) && !ib.Pos);
    CHECK(!Ps4Gfx7EmitTessellationRings(&ib, 0x3456789a00ull, 0x2000, 0x800) && !ib.Pos);
    CHECK(Ps4Gfx7EmitTessellationRings(&ib, 0x3456789a00ull, 0x2000, 0x405));
    CHECK(ib.Pos == RTL_NUMBER_OF(rings) && !memcmp(words, rings, sizeof(rings)));
}

#include "ps4_gfx7_tess_tri_packets.h"

static void TestTessTriProbePackets(void)
{
    const PS4_GFX7_STAGE ls = {0x123434567800ull, 0x2c0000, 0};
    const PS4_GFX7_STAGE hs = {0x123434567900ull, 0x2c0041, 0x88};
    const PS4_GFX7_STAGE ds = {0x123434567a00ull, 0x22c0000, 0x80};
    const PS4_GFX7_STAGE hs_with_scratch = {0x123434567900ull, 0x2c0041, 0x89};
    const ULONGLONG factors = 0x1234560000ull, results = 0x1245670000ull;
    const ULONG tail[] = {0xc0047600, 0x10c, 0x34560000, 0x12, 0x18000, 0x24fac,
        0xc0016900, 0x100002aa, 0x100000,
        0xc0016900, 0x001, 0x11000102,
        0xc0024600, 0x115, 0x45670000, 0x12,
        0xc0002f00, 1, 0xc0002a00, 0, 0xc0012d00, 3, 2,
        0xc0024600, 0x115, 0x45670008, 0x12, 0xc0016900, 0x001, 0};
    ULONG words[96];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(!Ps4Gfx3dEmitTessTriProbe(&ib, &ls, &hs, &ds, factors, 4, 0, results) && !ib.Pos);
    CHECK(!Ps4Gfx3dEmitTessTriProbe(&ib, &ls, &hs_with_scratch, &ds, factors, 0x6000, 0, results) && !ib.Pos);
    CHECK(!Ps4Gfx3dEmitTessTriProbe(&ib, &ls, &hs, &ds, factors, 0x6000, 0, factors + 8) && !ib.Pos);
    CHECK(!Ps4Gfx3dEmitTessTriProbe(&ib, &ls, &hs, &ds, (1ull << 40) - 256, 65, 0, results) && !ib.Pos);
    CHECK(Ps4Gfx3dEmitTessTriProbe(&ib, &ls, &hs, &ds, factors, 0x6000, 0x0fe, results));
    CHECK(ib.Pos == 52 + RTL_NUMBER_OF(tail) && !memcmp(words + 52, tail, sizeof(tail)));
    CHECK(ReadPm4Register(&ib, 0x79, 0x250) == 0x12345600);
    CHECK(ReadPm4Register(&ib, 0x69, 0x200002d6) == 0xc301);
    CHECK(ReadPm4Register(&ib, 0x79, 0x10000242) == 9);
}

static NTSTATUS Ps4Gmc7VramAlloc(PPS4_GMC7_STATE gmc, ULONGLONG bytes, ULONGLONG align,
                               BOOLEAN map, PS4_GPU_ALLOC *allocation)
{
    CHECK((align == 0x80000 || align == 512 || align == 4096) && map);
    if (gmc->Failure)
        return gmc->Failure;
    allocation->Size = (bytes + 4095) & ~4095ull;
    allocation->GpuMcAddr = gmc->Address;
    allocation->CpuVa = malloc(allocation->Size);
    CHECK(allocation->CpuVa);
    memset(allocation->CpuVa, 0xab, allocation->Size);
    ++gmc->Allocations;
    return STATUS_SUCCESS;
}

static void Ps4Gmc7VramFree(PPS4_GMC7_STATE gmc, PS4_GPU_ALLOC *allocation)
{
    if (allocation == &FixtureDma->BounceVram)
    {
        CHECK(gmc == FixtureDma->Gmc);
        ReleaseDmaResource();
        return;
    }
    free(allocation->CpuVa);
    memset(allocation, 0, sizeof(*allocation));
    ++gmc->Frees;
}

#include "ps4_gfx7_tess_tri_backing.h"
#include "ps4_gfx7_advanced_probe_shaders.h"
#include "ps4_gfx7_geometry_gs_probe.h"
#include "ps4_gfx7_gs_so_probe.h"
#include "ps4_gfx7_tess_probe.h"
#include "ps4_gfx7_tess_gs_probe.h"

/* Tessellation raster fixtures */

#include "ps4_gfx7_advanced_probe_packets.h"

static NTSTATUS TestBuildTessRaster(const PS4_WDDM_3D_CMD *cmd, const PS4_WDDM_3D_ADDRS *addrs,
                                   void *cpu, ULONGLONG mc, ULONG bytes, PULONGLONG ib, PULONG dwords)
{
    PS4_IB_BUILDER stream;
    CHECK(cmd->RtvWidth == 8 && cmd->RtvHeight == 8 && cmd->RtvPitchBytes == 256 &&
          cmd->RtvFormat == PS4_3D_FMT_B8G8R8A8_UNORM &&
          cmd->ScissorLeft == 2 && cmd->ScissorTop == 5 && cmd->ScissorRight == 3 && cmd->ScissorBottom == 6 &&
          cmd->ViewportWidth == 8 && cmd->ViewportHeight == 8 &&
          cmd->DrawFlags == PS4_3D_DRAW_SCISSOR_ENABLE &&
          addrs->Rtv == addrs->ProbeTessTri->RtvMc && addrs->PsCode == 0x21100 && bytes == PS4_TESS_TRI_IB_BYTES);
    CHECK(cmd->Vs.CodeSizeBytes == sizeof(Ps4GcnVsOcclusionProbe) &&
          cmd->Ps.CodeSizeBytes == sizeof(Ps4GcnPsOcclusionProbe) &&
          Ps4GcnVsOcclusionProbe[0] == 0x7e060280 && Ps4GcnPsOcclusionProbe[0] == 0x7e0002f2);
    Ps4IbInit(&stream, (PULONG)((PUCHAR)cpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (bytes - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    CHECK(Ps4Gfx7BuildTessTriDraw(&stream, addrs->ProbeTessTri));
    *ib = mc + PS4_WDDM_3D_SLOT_IB_OFF;
    *dwords = stream.Pos;
    return STATUS_SUCCESS;
}

static NTSTATUS TestBuildAdvancedRaster(const PS4_WDDM_3D_CMD *cmd, const PS4_WDDM_3D_ADDRS *addrs,
                                       void *cpu, ULONGLONG mc, ULONG bytes, PULONGLONG ib, PULONG dwords)
{
    const PS4_GFX7_ADVANCED_PROBE *probe = addrs->ProbeAdvanced;
    const PS4_GPU_ALLOC *bo = &SrvProbe->PointGsProbeBo;
    PUCHAR base = bo->CpuVa;
    ULONG *table = cpu;
    const ULONG *desc;
    PS4_IB_BUILDER stream;
    ULONG draw;

    CHECK(cmd->RtvWidth == 8 && cmd->RtvHeight == 8 && cmd->RtvPitchBytes == 256 &&
          cmd->ScissorLeft == 1 && cmd->ScissorTop == 6 && cmd->ScissorRight == 2 && cmd->ScissorBottom == 7 &&
          cmd->Topology == PS4_3D_TOPO_POINTLIST &&
          cmd->VertexOrIndexCount == 1 && cmd->InstanceCount == 1);
    CHECK(probe->RingMc == bo->GpuMcAddr && probe->RingMc + probe->RingBytes == probe->Stages[0].Address &&
          addrs->Rtv + 2048 == mc && mc + bytes <= bo->GpuMcAddr + bo->Size &&
          addrs->VsCode == probe->Stages[2].Address &&
          !memcmp(base + (addrs->PsCode - bo->GpuMcAddr), Ps4GcnPsOcclusionProbe, sizeof(Ps4GcnPsOcclusionProbe)));
    memset(table, 0, PS4_3D_VS_TBL_SIZE);
    Ps4IbInit(&stream, (PULONG)((PUCHAR)cpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (bytes - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    CHECK(Ps4Gfx7EmitAdvancedProbeDraw(&stream, probe, mc, table));
    draw = stream.Pos - 10;
    CHECK(stream.Base[draw] == 0xc0012d00 && stream.Base[draw + 1] == cmd->VertexOrIndexCount);
    desc = table + PS4_PROBE_ES_RING_DESC_OFFSET / sizeof(ULONG);
    CHECK(desc[0] == (ULONG)probe->RingMc && desc[1] & (1u << 31));
    CHECK(ReadPm4Register(&stream, 0x76, 0xcc) == (ULONG)mc &&
          ReadPm4Register(&stream, 0x76, 0xcd) == (ULONG)(mc >> 32) &&
          ReadPm4Register(&stream, 0x76, 0xc7) == 0xffff &&
          ReadPm4Register(&stream, 0x76, 0x87) == 0xffff &&
          ReadPm4Register(&stream, 0x69, 0x2d5) == 0xb0);
    AdvancedZpass = (void *)(base + (probe->ZpassMc - bo->GpuMcAddr));
    *ib = mc + PS4_WDDM_3D_SLOT_IB_OFF;
    *dwords = stream.Pos;
    SrvProbe->NextSlot = stream.Pos;
    SrvProbe->IbBo.GpuMcAddr = *ib;
    SrvProbe->IbBo.CpuVa = (PUCHAR)stream.Base;
    return STATUS_SUCCESS;
}

static NTSTATUS TestSubmitAdvancedRaster(ULONGLONG ib, ULONG dwords, PULONGLONG fence)
{
    const ULONG *tail = (const ULONG *)SrvProbe->IbBo.CpuVa + SrvProbe->NextSlot;
    const ULONG detach[] = {0xc0004600, 0x40f, 0xc0004600, 0x24,
        0xc0016900, 0x2d5, 0, 0xc0016900, 0x290, 0, 0xc0017900, 0x10000242, 4};
    CHECK(SrvProbe->AdvancedProbePending && ib == SrvProbe->IbBo.GpuMcAddr &&
          dwords >= SrvProbe->NextSlot + RTL_NUMBER_OF(detach) && !memcmp(tail, detach, sizeof(detach)));
    if (AdvancedSubmitStatus != STATUS_SUCCESS)
        return AdvancedSubmitStatus;
    CHECK(AdvancedZpass->Counters[0][0] == 0);
    AdvancedZpass->Counters[0][0] = PS4_3D_OCCLUSION_VALID | 37;
    AdvancedZpass->Counters[0][1] = PS4_3D_OCCLUSION_VALID | (37 + AdvancedSamples);
    *fence = ++SrvProbeDraws;
    return STATUS_SUCCESS;
}

static ULONG GeometryGsDraws, GeometryGsBadDraw, GeometryGsBadDword;
static NTSTATUS GeometryGsSubmitStatus;
static const PS4_WDDM_3D_CMD *GeometryGsCmd;

/* Runs the shared GS emission on the probe's record; the rest of the draw is not modelled. */
static NTSTATUS TestBuildGeometryGs(const PS4_WDDM_3D_CMD *cmd, const PS4_WDDM_3D_ADDRS *addrs,
                                   void *cpu, ULONGLONG mc, ULONG bytes, PULONGLONG ib, PULONG dwords)
{
    const PS4_GS_PROBE_CASE *test = &Ps4GsProbeCases[GeometryGsDraws];
    const PS4_GPU_ALLOC *bo = &SrvProbe->GeometryGsProbeBo;
    const BOOLEAN table = Ps4WddmDrawUsesGsTable(cmd) != 0;
    PUCHAR base = bo->CpuVa;
    PS4_IB_BUILDER stream;

    CHECK(PS4_WDDM_3D_CMD_LAYOUT_VERSION(cmd) == (test->Mrt ? PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT :
                                                 PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS));
    CHECK(Ps4WddmValidPointGsDraw(cmd) && cmd->Topology == test->Topology &&
          cmd->VertexOrIndexCount == test->VertexCount && cmd->InstanceCount == 1 &&
          (addrs->Mrt != NULL) == (test->Mrt != 0));
    CHECK(addrs->PointGsRing == bo->GpuMcAddr && cmd->PointGs.RingBytes <= addrs->GsCode - bo->GpuMcAddr &&
          mc + bytes <= bo->GpuMcAddr + bo->Size && addrs->Rtv + 2 * PS4_GS_PROBE_TARGET_BYTES <= mc &&
          !memcmp(base + (addrs->GsCode - bo->GpuMcAddr), Ps4GsProbeShaders[test->Shader].Code,
                  Ps4GsProbeShaders[test->Shader].Bytes) &&
          !memcmp(base + (addrs->VsCode - bo->GpuMcAddr), Ps4GsProbeEsCode, sizeof(Ps4GsProbeEsCode)));
    if (table)
    {
        CHECK(cmd->GsBindings.Cbs[0] == 5 && cmd->GsBindings.Cbs[13] == PS4_3D_MAX_VS_CBS + 2 &&
              cmd->GsBindings.Cbs[1] == PS4_3D_GS_BINDING_UNUSED && addrs->VsCbs[5] && addrs->PsCbs[2] &&
              addrs->PsSrvs[cmd->GsBindings.Srvs[0]] && addrs->PsSrvs[cmd->GsBindings.Srvs[1]]);
        CHECK(*(PULONG)(base + (addrs->PsCbs[2] - bo->GpuMcAddr) + 20) == Ps4GsProbeFloatBits(234));
    }
    memset(cpu, 0, bytes);
    Ps4IbInit(&stream, (PULONG)((PUCHAR)cpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (bytes - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    CHECK(Ps4Gfx3dEmitPointGsDraw(&stream, cmd, addrs, table ? mc + PS4_3D_GS_TBL_OFFSET : 0, 0x500000000ULL, cpu));
    CHECK(ReadPm4Register(&stream, 0x69, 0x2e4) == (Ps4GsProbeShaders[test->Shader].Instances << 2 | 1) &&
          ReadPm4Register(&stream, 0x69, 0x2d5) == 0xb0 &&
          ReadPm4Register(&stream, 0x76, 0x88) == (ULONG)(addrs->GsCode >> 8));
    GeometryGsCmd = cmd;
    *ib = mc + PS4_WDDM_3D_SLOT_IB_OFF;
    *dwords = GeometryGsDwords = stream.Pos;
    return STATUS_SUCCESS;
}

static NTSTATUS TestSubmitGeometryGs(ULONGLONG ib, ULONG dwords, PULONGLONG fence)
{
    const PS4_GPU_ALLOC *bo = &SrvProbe->GeometryGsProbeBo;
    ULONG *pixels = (ULONG *)((PUCHAR)bo->CpuVa + (GeometryGsCmd->RtvAddress - bo->GpuMcAddr));
    ULONG target, i;

    CHECK(SrvProbe->AdvancedProbePending && !SrvProbe->GeometryGsProbePassed &&
          dwords > GeometryGsDwords && ib > bo->GpuMcAddr);
    if (GeometryGsSubmitStatus != STATUS_SUCCESS)
        return GeometryGsSubmitStatus;
    for (target = 0; target < 2; ++target, pixels += PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG))
        for (i = 0; i < PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++i)
        {
            ULONG pixel = i / 4;
            CHECK(pixels[i] == PS4_GS_PROBE_GUARD);
            pixels[i] = Ps4GsProbeExpected(&Ps4GsProbeCases[GeometryGsDraws], target,
                                           pixel % PS4_GS_PROBE_WIDTH, pixel / PS4_GS_PROBE_WIDTH, i % 4);
            if (GeometryGsDraws == GeometryGsBadDraw &&
                target * PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG) + i == GeometryGsBadDword)
                pixels[i] ^= 1;
        }
    ++GeometryGsDraws;
    *fence = ++SrvProbeDraws;
    return STATUS_SUCCESS;
}

static NTSTATUS TestBuildGsSo(const PS4_WDDM_3D_CMD *cmd, const PS4_WDDM_3D_ADDRS *addrs,
                             void *cpu, ULONGLONG mc, ULONG bytes, PULONGLONG ib, PULONG dwords)
{
    const PS4_GS_SO_PROBE_CASE *test = &Ps4GsSoProbeCases[GeometryGsDraws];
    const PS4_GPU_ALLOC *bo = &SrvProbe->GsSoProbeBo;
    const PS4_3D_POINT_GS_DRAW *geometry = test->Buffers ? &cmd->GsSo.Geometry : &cmd->PointGs;
    const ULONGLONG data = bo->GpuMcAddr + bo->Size - RTL_NUMBER_OF(Ps4GsSoProbeCases) * 16384 -
                           PS4_GS_PROBE_TARGET_BYTES - 4096;
    PS4_IB_BUILDER stream;
    ULONG i;

    CHECK(mc + bytes <= bo->GpuMcAddr + bo->Size && addrs->ProbeGeometryGs == !test->Vertex);
    if (test->Vertex)
        CHECK(!cmd->GsSo.GeometryPresent && !addrs->PointGsRing && !addrs->GsCode &&
              !memcmp((PUCHAR)bo->CpuVa + (addrs->VsCode - bo->GpuMcAddr),
                      Ps4GsSoProbeVsCode, sizeof(Ps4GsSoProbeVsCode)));
    else
        CHECK(addrs->PointGsRing == bo->GpuMcAddr && addrs->PointGsRing + geometry->RingBytes <= addrs->VsCode &&
              !memcmp((PUCHAR)bo->CpuVa + (addrs->GsCopyVsCode - bo->GpuMcAddr),
                      Ps4GsSoProbeShaders[test->RasterizedStream == 1 ? 2 : 1].Code,
                      geometry->GsCopyVs.CodeSizeBytes));
    CHECK((addrs->Rtv != 0) == (test->RasterizedStream != PS4_GS_SO_PROBE_NO_RASTER));
    CHECK(addrs->Indirect == (test->Indirect ? data + PS4_GS_SO_PROBE_ARGS * 4 : 0) &&
          !cmd->VertexOrIndexCount == test->Indirect);
    if (test->Buffers)
        CHECK(Ps4WddmValidSoDraw(cmd) && cmd->GsSo.RasterizedStream == test->RasterizedStream);
    else
        CHECK(Ps4WddmValidPointGsDraw(cmd) && Ps4WddmDrawUsesGsStreams(cmd));
    for (i = 0; i < 4; ++i)
        CHECK(!((test->Buffers >> i) & 1) ||
              (addrs->SoBuffers[i] == data + i * PS4_GS_SO_PROBE_REGION_DWORDS * 4 &&
               addrs->SoCursors[i] == data + (PS4_GS_SO_PROBE_CURSORS + i) * 4));
    CHECK(!(cmd->DrawFlags & PS4_3D_DRAW_SO_STATS) == !(GsSoStats && test->Buffers) &&
          addrs->ProbeSoStats == (GsSoStats && test->Buffers) &&
          addrs->Dst == (addrs->ProbeSoStats ? data + PS4_GS_SO_PROBE_STATS * 4 : 0));
    memset(cpu, 0, bytes);
    Ps4IbInit(&stream, (PULONG)((PUCHAR)cpu + PS4_WDDM_3D_SLOT_IB_OFF),
              (bytes - PS4_WDDM_3D_SLOT_IB_OFF) / sizeof(ULONG));
    if (test->Vertex)
        Ps4IbWrite(&stream, 0);
    else
    {
        CHECK(test->Buffers ? Ps4Gfx3dEmitGsSoDraw(&stream, cmd, addrs, 0, mc, cpu)
                            : Ps4Gfx3dEmitPointGsDraw(&stream, cmd, addrs, 0, mc, cpu));
        CHECK(ReadPm4Register(&stream, 0x76, 0x50) == (ULONG)mc &&
              ReadPm4Register(&stream, 0x69, 0x29a) == 24 * 4 && ReadPm4Register(&stream, 0x69, 0x2da) == 2);
    }
    *ib = mc + PS4_WDDM_3D_SLOT_IB_OFF;
    *dwords = GeometryGsDwords = stream.Pos;
    return STATUS_SUCCESS;
}

static NTSTATUS TestSubmitGsSo(PULONGLONG fence)
{
    const PS4_GS_SO_PROBE_CASE *test = &Ps4GsSoProbeCases[GeometryGsDraws];
    const PS4_GPU_ALLOC *bo = &SrvProbe->GsSoProbeBo;
    PUCHAR slots = (PUCHAR)bo->CpuVa + bo->Size - RTL_NUMBER_OF(Ps4GsSoProbeCases) * 16384;
    ULONG *pixels = (ULONG *)(slots - PS4_GS_PROBE_TARGET_BYTES), *data = pixels - 1024, i;

    CHECK(SrvProbe->AdvancedProbePending && !SrvProbe->GsSoProbePassed);
    CHECK(data[PS4_GS_SO_PROBE_ARGS] == 6 && data[PS4_GS_SO_PROBE_ARGS + 1] == 1 &&
          !data[PS4_GS_SO_PROBE_ARGS + 2] && !data[PS4_GS_SO_PROBE_ARGS + 3]);
    if (GeometryGsSubmitStatus != STATUS_SUCCESS)
        return GeometryGsSubmitStatus;
    for (i = 0; i < PS4_GS_PROBE_TARGET_BYTES / 4; ++i)
        pixels[i] = Ps4GsSoProbePixel(test, i / 4 % 64, i / 256, i % 4);
    for (i = 0; i < PS4_GS_SO_PROBE_CURSORS; ++i)
    {
        CHECK(test->Append || data[i] == PS4_GS_SO_PROBE_GUARD);
        data[i] = Ps4GsSoProbeExpected(test, i / PS4_GS_SO_PROBE_REGION_DWORDS, i % PS4_GS_SO_PROBE_REGION_DWORDS);
    }
    for (i = 0; i < 4; ++i)
        data[PS4_GS_SO_PROBE_CURSORS + i] = Ps4GsSoProbeCursor(test, i);
    for (i = 0; GsSoStats && i < 4; ++i)
    {
        PS4_3D_SO_STATS_RESULT *stats = (PS4_3D_SO_STATS_RESULT *)(data + PS4_GS_SO_PROBE_STATS);
        ULONGLONG written = 0, needed = 0;

        CHECK(!stats->Counters[0][i][0] && !stats->Counters[1][i][1]);
        if (!Ps4GsSoProbeStatistics(GeometryGsDraws, i, &written, &needed))
            continue;
        CHECK(written <= needed);
        stats->Counters[0][i][0] = stats->Counters[0][i][1] = PS4_3D_SO_STATS_VALID | (1000 + i);
        stats->Counters[1][i][GsSoStats == 2] = stats->Counters[0][i][0] + needed;
        stats->Counters[1][i][GsSoStats != 2] = stats->Counters[0][i][0] + written;
        if (GsSoStats == 3 && i == 3)
            stats->Counters[1][i][0] &= ~PS4_3D_SO_STATS_VALID;
    }
    if (GeometryGsDraws == GeometryGsBadDraw)
        data[GeometryGsBadDword] ^= 1; /* The target follows 1024 data DWORDs. */
    ++GeometryGsDraws;
    *fence = ++SrvProbeDraws;
    return STATUS_SUCCESS;
}

static BOOLEAN GeometryGsPoolFails;
static ULONG GeometryGsPoolUses;
#undef ExFreePoolWithTag
#define ExAllocatePoolWithTag(type, bytes, tag) \
    (GeometryGsPoolFails ? NULL : (++GeometryGsPoolUses, malloc(bytes)))
#define ExFreePoolWithTag(alloc, tag) (--GeometryGsPoolUses, free(alloc))
/* Tessellation fence implementation */

static void TestAdvancedProbes(void)
{
    PS4_GMC7_STATE gmc = {.Address = 0x1200000000ull, .PciDeviceId = 0x9923};
    PS4_GFX3D_STATE state = {.Gfx = &Gfx, .Gmc = &gmc, .Initialized = TRUE};

    Gfx.Config.NumShaderEngines = 2;
    SrvProbe = &state;
    SrvProbeDraws = 0;
    AdvancedSamples = 1;
    AdvancedSubmitStatus = STATUS_INSUFFICIENT_RESOURCES;
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&state) == STATUS_INSUFFICIENT_RESOURCES &&
          !state.AdvancedProbePending && !state.PointGsProbeBo.Size && gmc.Frees == 1 &&
          !state.PointGsProbePassed);
    AdvancedSubmitStatus = STATUS_SUCCESS;
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&state) == STATUS_SUCCESS &&
          !state.AdvancedProbePending && state.PointGsProbeBo.Size && gmc.Frees == 1 &&
          state.PointGsProbePassed);
    Ps4Gmc7VramFree(&gmc, &state.PointGsProbeBo);
    state.PointGsProbePassed = FALSE;

    AdvancedSamples = 0;
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&state) == STATUS_DATA_ERROR &&
          !state.AdvancedProbePending && state.PointGsProbeBo.Size && gmc.Frees == 2 &&
          !state.PointGsProbePassed);
    Ps4Gmc7VramFree(&gmc, &state.PointGsProbeBo); /* End host allocation lifetime after completed fence. */

    AdvancedSamples = 1;
    SrvProbeTimeOutAt = 3;
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&state) == STATUS_IO_TIMEOUT &&
          state.AdvancedProbePending && state.PointGsProbeBo.Size && gmc.Frees == 3 &&
          !state.PointGsProbePassed);
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&state) == STATUS_INVALID_DEVICE_STATE &&
          SrvProbeDraws == 3 && gmc.Allocations == 4);

    /* End the host model's device lifetime; don't simulate GPU reset. */
    Ps4Gmc7VramFree(&gmc, &state.PointGsProbeBo);
    SrvProbe = NULL;
    AdvancedZpass = NULL;
    SrvProbeTimeOutAt = 0;
    Gfx.Config.NumShaderEngines = 0;
}

static NTSTATUS RunGeometryGsProbe(PPS4_GFX3D_STATE state, ULONG badDraw, ULONG badDword, ULONG timeOutAt)
{
    NTSTATUS status;

    GeometryGsDwords = 1;
    GeometryGsDraws = SrvProbeDraws = 0;
    GeometryGsBadDraw = badDraw;
    GeometryGsBadDword = badDword;
    SrvProbeTimeOutAt = timeOutAt;
    status = Ps4Gfx3dProbeGeometryGs(state);
    GeometryGsDwords = SrvProbeTimeOutAt = 0;
    CHECK(!GeometryGsPoolUses);
    return status;
}

static void TestGeometryGsProbe(void)
{
    enum { Cases = RTL_NUMBER_OF(Ps4GsProbeCases), TargetDwords = PS4_GS_PROBE_TARGET_BYTES / 4 };
    /* A covered pixel, an uncovered one, a guard row, and the unused second target. */
    static const ULONG bad[][2] = {
        {0, (2 * 64 + 2) * 4}, {0, TargetDwords + (5 * 64 + 29) * 4 + 3}, {Cases - 1, 0},
        {3, 12 * 64 * 4}, {5, TargetDwords + (3 * 64 + 3) * 4},
        {Cases - 1, (3 * 64 + 1) * 4}
    };
    PS4_GMC7_STATE gmc = {.Address = 0x1200000000ull, .PciDeviceId = 0x9923};
    PS4_GFX3D_STATE state = {.Gfx = &Gfx, .Gmc = &gmc, .Initialized = TRUE};
    ULONG topologies = 0, i;

    SrvProbe = &state;
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_NOT_SUPPORTED); /* Unknown SE count. */
    Gfx.Config.NumShaderEngines = 2;
    /* The point probe has to pass first. */
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_INVALID_DEVICE_STATE && !gmc.Allocations);
    state.PointGsProbeBo.Size = 1; /* A failed point probe keeps its allocation. */
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_INVALID_DEVICE_STATE && !gmc.Allocations);
    state.PointGsProbePassed = TRUE;
    GeometryGsPoolFails = TRUE;
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_INSUFFICIENT_RESOURCES);
    GeometryGsPoolFails = FALSE;
    GeometryGsSubmitStatus = STATUS_INSUFFICIENT_RESOURCES;
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_INSUFFICIENT_RESOURCES &&
          !state.AdvancedProbePending && !state.GeometryGsProbeBo.Size && gmc.Frees == 1);
    GeometryGsSubmitStatus = STATUS_SUCCESS;

    for (i = 0; i < RTL_NUMBER_OF(bad); ++i)
    {
        state.GeometryGsProbePassed = TRUE; /* A failed run must clear a stale result. */
        CHECK(RunGeometryGsProbe(&state, bad[i][0], bad[i][1], 0) == STATUS_DATA_ERROR &&
              GeometryGsDraws == bad[i][0] + 1 && !state.GeometryGsProbePassed &&
              !state.AdvancedProbePending && state.GeometryGsProbeBo.Size);
        Ps4Gmc7VramFree(&gmc, &state.GeometryGsProbeBo);
    }
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_SUCCESS && GeometryGsDraws == Cases &&
          state.GeometryGsProbePassed && !state.AdvancedProbePending && state.WddmNeedsClearState == 1);
    /* The allocation of the finished probe stays; a second run must not free it. */
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 0) == STATUS_INVALID_DEVICE_STATE &&
          state.GeometryGsProbeBo.Size && !state.GeometryGsProbePassed);
    Ps4Gmc7VramFree(&gmc, &state.GeometryGsProbeBo);
    CHECK(RunGeometryGsProbe(&state, ~0u, 0, 3) == STATUS_IO_TIMEOUT && GeometryGsDraws == 3 &&
          !state.GeometryGsProbePassed && state.AdvancedProbePending && state.GeometryGsProbeBo.Size);

    /* Every topology that a qualified record may use has a draw. */
    for (i = 0; i < Cases; ++i)
        topologies |= 1u << Ps4GsProbeCases[i].Topology;
    CHECK(topologies == ((2u << PS4_3D_TOPO_TRISTRIP_ADJ) - (1u << PS4_3D_TOPO_LINELIST)));

    free(state.GeometryGsProbeBo.CpuVa); /* End the host model's device lifetime. */
    SrvProbe = NULL;
    Gfx.Config.NumShaderEngines = 0;
}

static NTSTATUS RunGsSoProbe(PPS4_GFX3D_STATE state, ULONG badDraw, ULONG badDword, ULONG timeOutAt)
{
    NTSTATUS status;

    GsSoProbe = TRUE;
    GeometryGsDwords = 1;
    GeometryGsDraws = SrvProbeDraws = 0;
    GeometryGsBadDraw = badDraw;
    GeometryGsBadDword = badDword;
    SrvProbeTimeOutAt = timeOutAt;
    status = Ps4Gfx3dProbeGeometryStreamOutput(state, GsSoStats != 0);
    GeometryGsDwords = SrvProbeTimeOutAt = 0;
    GsSoProbe = FALSE;
    CHECK(!GeometryGsPoolUses);
    return status;
}

static void TestGsSoProbe(void)
{
    /* A stored component, a gap, a cursor and a pixel. */
    static const ULONG bad[][2] = {
        {0, 3}, {1, 2}, {2, PS4_GS_SO_PROBE_CURSORS + 3}, {3, 1024 + 64 * 4}, {1, 1024}
    };
    PS4_GMC7_STATE gmc = {.Address = 0x1200000000ull, .PciDeviceId = 0x9923};
    PS4_GFX3D_STATE state = {.Gfx = &Gfx, .Gmc = &gmc, .Initialized = TRUE, .GeometryGsProbePassed = TRUE,
                             .CompiledVsSoProbePassed = TRUE};
    ULONG i;

    SrvProbe = &state;
    CHECK(RunGsSoProbe(&state, ~0u, 0, 0) == STATUS_NOT_SUPPORTED && !gmc.Allocations);
    state.MultiSlotSoProbePassed = TRUE;
    GeometryGsSubmitStatus = STATUS_INSUFFICIENT_RESOURCES;
    CHECK(RunGsSoProbe(&state, ~0u, 0, 0) == STATUS_INSUFFICIENT_RESOURCES &&
          !state.AdvancedProbePending && !state.GsSoProbeBo.Size && gmc.Frees == 1);
    GeometryGsSubmitStatus = STATUS_SUCCESS;
    for (i = 0; i < RTL_NUMBER_OF(bad); ++i)
    {
        state.GsSoProbePassed = state.SoStatsProbePassed = TRUE; /* A failed run must clear a stale result. */
        GsSoStats = i & 1;
        CHECK(RunGsSoProbe(&state, bad[i][0], bad[i][1], 0) == STATUS_DATA_ERROR &&
              GeometryGsDraws == bad[i][0] + 1 && !state.GsSoProbePassed && !state.SoStatsProbePassed &&
              state.GsSoProbeBo.Size);
        Ps4Gmc7VramFree(&gmc, &state.GsSoProbeBo);
    }
    /* Only exact counts qualify the statistics; the rest of the result does not depend on them. */
    for (GsSoStats = 0; GsSoStats < 4; ++GsSoStats)
    {
        CHECK(RunGsSoProbe(&state, ~0u, 0, 0) == STATUS_SUCCESS && state.GsSoProbePassed &&
              state.SoStatsProbePassed == (GsSoStats == 1) &&
              GeometryGsDraws == RTL_NUMBER_OF(Ps4GsSoProbeCases) && !state.AdvancedProbePending);
        Ps4Gmc7VramFree(&gmc, &state.GsSoProbeBo);
    }
    GsSoStats = 0;
    CHECK(RunGsSoProbe(&state, ~0u, 0, 2) == STATUS_IO_TIMEOUT && !state.GsSoProbePassed &&
          state.AdvancedProbePending && state.GsSoProbeBo.Size);
    free(state.GsSoProbeBo.CpuVa); /* End the host model's device lifetime. */
    SrvProbe = NULL;
}

static void TestGeometryGsQualificationGate(void)
{
    PS4_WDDM_3D_CMD cmd = {0};

    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_POINT_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, FALSE, FALSE));
    CHECK(Ps4WddmGeometryGsQualified(&cmd, TRUE, FALSE));

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, FALSE, TRUE));
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, TRUE, FALSE));
    CHECK(Ps4WddmGeometryGsQualified(&cmd, TRUE, TRUE));
}

static void TestTessTriBacking(void)
{
    const ULONG detach[] = {0xc0004600, 0x40f, 0xc0004600, 0x24,
        0xc0017900, 0x24e, 0x6000, 0xc0017900, 0x24f, 254,
        0xc0017900, 0x250, 0x12107f00,
        0xc0016900, 0x2d5, 0, 0xc0017900, 0x10000242, 4};
    PS4_GMC7_STATE gmc = {.Address = 0x1200000000ull, .PciDeviceId = 0x9923};
    PS4_GFX7_TESS_TRI_BACKING backing = {0};
    PS4_GFX3D_STATE state = {.Gfx = &Gfx, .Gmc = &gmc, .Lock = 1,
        .Initialized = TRUE, .ShaderBo = {.GpuMcAddr = 0x20000}};
    PS4_3D_OCCLUSION_RESULT zero = {0};
    PS4_3D_OCCLUSION_RESULT *result;
    ULONGLONG samples = 42;
    ULONGLONG fence;
    ULONG words[128];
    ULONG draw_end;
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(!Ps4Gfx7BuildTessTriDraw(&ib, &backing) && !ib.Pos);
    CHECK(Ps4Gfx7PrepareTessTriBacking(&gmc, 0x6000, 0, 0, &backing) == STATUS_INVALID_PARAMETER);
    gmc.Failure = STATUS_INSUFFICIENT_RESOURCES;
    CHECK(Ps4Gfx7PrepareTessTriBacking(&gmc, 0x6000, 4, 0, &backing) == gmc.Failure && !backing.Bo.Size);
    gmc.Failure = STATUS_SUCCESS;
    gmc.Address += 256;
    CHECK(Ps4Gfx7PrepareTessTriBacking(&gmc, 0x6000, 4, 0, &backing) == STATUS_INVALID_ADDRESS);
    CHECK(!backing.Bo.Size && gmc.Allocations == 1 && gmc.Frees == 1);

    gmc.Address -= 256;
    CHECK(Ps4Gfx7PrepareTessTriBacking(&gmc, 0x6000, 4, 0x80, &backing) == STATUS_SUCCESS);
    CHECK(backing.FactorMc == gmc.Address + 0x20000 && backing.Ls.Address == gmc.Address + 0x38000);
    CHECK(backing.RtvMc + 2048 <= gmc.Address + backing.Bo.Size);
    result = (void *)((char *)backing.Bo.CpuVa + (backing.ZpassMc - gmc.Address));
    CHECK(!memcmp(result, &zero, sizeof(zero)));
    CHECK(Ps4Gfx7BuildTessTriDraw(&ib, &backing));
    CHECK(ReadPm4Register(&ib, 0x79, 0x250) == (ULONG)(backing.FactorMc >> 8));
    CHECK(ReadPm4Register(&ib, 0x76, 0x148) == (ULONG)(backing.Ls.Address >> 8));
    CHECK(Ps4Gfx7MarkTessTriSubmitted(&backing));
    CHECK(!Ps4Gfx7MarkTessTriSubmitted(&backing) && !Ps4Gfx7BuildTessTriDraw(&ib, &backing));
    result->Counters[0][0] = PS4_3D_OCCLUSION_VALID | 7;
    result->Counters[0][1] = PS4_3D_OCCLUSION_VALID | 8;
    CHECK(!Ps4Gfx7ReadTessTriSamples(&backing, FALSE, &samples) && samples == 42);
    CHECK(!Ps4Gfx7ReleaseTessTriBacking(&gmc, &backing, FALSE));
    CHECK(Ps4Gfx7ReadTessTriSamples(&backing, TRUE, &samples) && samples == 1);
    CHECK(!Ps4Gfx7ReleaseTessTriBacking(&gmc, &backing, FALSE) && gmc.Frees == 1);
    CHECK(Ps4Gfx7ReleaseTessTriBacking(&gmc, &backing, TRUE) && gmc.Frees == 2 && !backing.Bo.Size);
    CHECK(Ps4Gfx7ReleaseTessTriBacking(&gmc, &backing, FALSE) && gmc.Frees == 2);

    CHECK(Ps4Gfx7PrepareTessTriBacking(&gmc, 0x6000, 0x204, 0, &backing) == STATUS_SUCCESS);
    CHECK(backing.FactorMc == gmc.Address + 0x10000);
    CHECK(Ps4Gfx7ReleaseTessTriBacking(&gmc, &backing, FALSE) && gmc.Frees == 3);

    CHECK(Ps4Gfx7PrepareLiverpoolTessTriBacking(&gmc, 4, &backing) == STATUS_NOT_SUPPORTED &&
          !backing.Bo.Size);
    CHECK(Ps4Gfx7PrepareLiverpoolTessTriBacking(&gmc, 2, &backing) == STATUS_SUCCESS);
    CHECK(backing.FactorMc == gmc.Address + 0x7f0000 && backing.Ls.Address == gmc.Address + 0x808000);
    CHECK(backing.Ls.Rsrc2 == 0);
    ib.Pos = 0;
    CHECK(Ps4Gfx7BuildTessTriDraw(&ib, &backing));
    CHECK(ReadPm4Register(&ib, 0x79, 0x24e) == 0x6000 && ReadPm4Register(&ib, 0x79, 0x24f) == 254);
    draw_end = ib.Pos;
    CHECK(!Ps4Gfx7EmitTessTriDetach(&ib, &backing, backing.FactorMc, 0x6000, 254) && ib.Pos == draw_end);
    CHECK(!Ps4Gfx7EmitTessTriDetach(&ib, &backing, backing.FactorMc + 0x80000, 0x6000, 254) &&
          ib.Pos == draw_end); /* TF is disjoint, but the replacement off-chip interval overlaps. */
    CHECK(Ps4Gfx7EmitTessTriDetach(&ib, &backing, 0x12107f0000ull, 0x6000, 254));
    CHECK(ib.Pos == draw_end + RTL_NUMBER_OF(detach) && !memcmp(words + draw_end, detach, sizeof(detach)));
    CHECK(backing.IbMc + PS4_TESS_TRI_IB_BYTES <= gmc.Address + backing.Bo.Size);
    Gfx.Config.NumShaderEngines = 2;
    SrvProbe = &state;
    {
        ULONG count = 0;
        const ULONG *full = (const ULONG *)((PUCHAR)backing.Bo.CpuVa +
                              (backing.IbMc - gmc.Address) + PS4_WDDM_3D_SLOT_IB_OFF);
        CHECK(Ps4Gfx3dBuildTessTriProbeIb(&state, &backing, 0x12107f0000ull, 0x6000, 254, &count) == STATUS_SUCCESS);
        CHECK(count > ib.Pos && !memcmp(full, words, ib.Pos * sizeof(ULONG)));
        state.NextSlot = count;
        state.IbBo.GpuMcAddr = backing.IbMc + PS4_WDDM_3D_SLOT_IB_OFF;
        CHECK(Ps4Gfx3dBuildTessTriProbeIb(&state, &backing, backing.FactorMc, 0x6000, 254, &count) ==
              STATUS_INVALID_PARAMETER && !count);
    }
    CHECK(Ps4Gfx3dFinishTessTriProbeLocked(&state, &backing, &samples) == STATUS_INVALID_DEVICE_STATE);
    state.Lock = 0;
    SrvProbeDraws = 18;
    SrvProbeTimeOutAt = 19;
    CHECK(Ps4Gfx3dRunTessTriProbe(&state, &backing, 0x12107f0000ull, 0x6000, 254,
                                 &fence, &samples) == STATUS_IO_TIMEOUT);
    CHECK(backing.GpuReferenced && backing.Fence == 19 && fence == 19 &&
          state.WddmNeedsClearState == 1 && gmc.Frees == 3);
    result = (void *)((char *)backing.Bo.CpuVa + (backing.ZpassMc - gmc.Address));
    result->Counters[0][0] = PS4_3D_OCCLUSION_VALID | 37;
    result->Counters[0][1] = PS4_3D_OCCLUSION_VALID | 38;
    SrvProbeTimeOutAt = 0;
    CHECK(Ps4Gfx3dRetireTessTriProbe(&state, &backing, &samples) == STATUS_SUCCESS && samples == 1);
    CHECK(!backing.Bo.Size && gmc.Frees == 4);
    SrvProbe = NULL;
    Gfx.Config.NumShaderEngines = 0;
}

static void TestPipelineStatsTransport(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION_MRT | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS,
                          .Op = PS4_3D_OP_DRAW};
    const ULONG expected[] = {0xc0004600, 0x19, 0xc0024600, 0x21e, 0x34567890, 0x1234,
                              0xc0024600, 0x21e, 0x345678e8, 0x1234, 0xc0004600, 0x1a};
    ULONG words[RTL_NUMBER_OF(expected)] = {0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    const UINT offset = FIELD_OFFSET(PS4_WDDM_3D_CMD, PipelineStatsAddress);
    BOOLEAN write, dsv;

    CHECK(sizeof(PS4_3D_PIPELINE_RESULT) == 176);
    CHECK(FIELD_OFFSET(PS4_3D_PIPELINE_SNAPSHOT, CsInvocations) == 80);
    CHECK(offset == FIELD_OFFSET(PS4_WDDM_3D_CMD, SrcAddress));
    CHECK(PS4_WDDM_3D_CMD_HAS_MRT(&cmd) && PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(&cmd));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && write && !dsv);
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS;
    CHECK(PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(&cmd) && PS4_WDDM_3D_CMD_HAS_PIPELINE_STATS(&cmd));
    CHECK(Ps4Wddm3dCmdTargetEngine(&cmd) == Ps4WddmEngineGfx);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && write && !dsv);
    cmd.Op = PS4_3D_OP_COPY_LINEAR;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    CHECK(Ps4IsValid3dPatchSlot(&cmd, offset, &write, &dsv) && !write);

    CHECK(!Ps4WddmValidPipelineStatsAddress(0));
    CHECK(!Ps4WddmValidPipelineStatsAddress(0x123434567894ull));
    CHECK(!Ps4WddmValidPipelineStatsAddress((1ull << 48) - 168));
    CHECK(Ps4WddmValidPipelineStatsAddress((1ull << 48) - 176));
    CHECK(Ps4WddmValidPipelineStatsAddress(0x123434567890ull));
    Ps4WddmEmitPipelineSnapshot(&ib, 0x123434567890ull, TRUE);
    Ps4WddmEmitPipelineSnapshot(&ib, 0x123434567890ull, FALSE);
    CHECK(ib.Pos == RTL_NUMBER_OF(expected));
    CHECK(!memcmp(words, expected, sizeof(expected)));
}

static void TestPipelineStatsAccumulation(void)
{
    PS4_3D_PIPELINE_SNAPSHOT totals = {0};
    PS4_3D_PIPELINE_RESULT sample = {
        .Before = {.IaPrimitives = 11, .PsInvocations = 53},
        .After = {.IaPrimitives = 12, .PsInvocations = 117},
    };

    CHECK(Ps4AccumulatePipelineStats(&totals, &sample, FALSE));
    CHECK(totals.IaPrimitives == 1 && totals.PsInvocations == 64);
    CHECK(Ps4AccumulatePipelineStats(&totals, &sample, TRUE));
    CHECK(totals.IaPrimitives == 2 && totals.PsInvocations == 64);

    sample.After.CsInvocations = ~0ull;
    CHECK(!Ps4AccumulatePipelineStats(&totals, &sample, FALSE));
    CHECK(totals.IaPrimitives == 2 && totals.PsInvocations == 64);
}

static void TestDispatchPipelineStats(void)
{
    const ULONG start[] = {0xc0004600, 0x19, 0xc0024600, 0x21e, 0x34567890, 0x1234};
    const ULONG direct[] = {0xc0031502, 2, 1, 3, 5};
    const ULONG indirect[] = {0xc0021102, 1, 0x87654320, 0x2345, 0xc0011602, 0, 5};
    const ULONG finish[] = {0xc0004600, 0x407, 0xc0034300, 0x08c40000, 0xffffffff, 0, 10,
                            0xc0024600, 0x21e, 0x345678e8, 0x1234, 0xc0004600, 0x1a};
    PS4_WDDM_3D_CMD cmd = {.DispatchGroups = {2, 1, 3}};
    ULONG words[48];
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};
    unsigned i;

    for (i = 0; i < 2; ++i)
    {
        const ULONG *dispatch = i ? indirect : direct;
        size_t dispatch_size = i ? sizeof(indirect) : sizeof(direct);

        ib.Pos = 0;
        cmd.DispatchFlags = i ? PS4_3D_DISPATCH_INDIRECT : 0;
        Ps4WddmEmitDispatch(&ib, &cmd, 0x234587654320ull, 0x123434567890ull, 0);
        CHECK(ib.Pos * sizeof(ULONG) == sizeof(start) + dispatch_size + sizeof(finish));
        CHECK(!memcmp(words, start, sizeof(start)));
        CHECK(!memcmp(words + RTL_NUMBER_OF(start), dispatch, dispatch_size));
        CHECK(!memcmp(words + RTL_NUMBER_OF(start) + dispatch_size / sizeof(ULONG), finish, sizeof(finish)));

        ib.Pos = 0;
        const ULONG guard[] = {0xc0034300, 0x00c40000, 0xffffffff, 0, 10,
            0xc0004200, 0, 0xc0032200, 0x34567800, 0x1234, 0, dispatch_size / sizeof(ULONG)};
        Ps4WddmEmitDispatch(&ib, &cmd, 0x234587654320ull, 0x123434567890ull, 0x123434567800ull);
        CHECK(!ib.Overflow && ib.Pos * sizeof(ULONG) == sizeof(start) + sizeof(guard) + dispatch_size + sizeof(finish));
        CHECK(!memcmp(words, start, sizeof(start)));
        CHECK(!memcmp(words + RTL_NUMBER_OF(start), guard, sizeof(guard)));
        CHECK(!memcmp(words + RTL_NUMBER_OF(start) + RTL_NUMBER_OF(guard), dispatch, dispatch_size));
        CHECK(!memcmp(words + RTL_NUMBER_OF(start) + RTL_NUMBER_OF(guard) + dispatch_size / sizeof(ULONG),
                      finish, sizeof(finish)));
    }
}

static void TestCustomBorderSampler(void)
{
    PS4_3D_SAMPLER_DESC sampler = {.AddressU = PS4_3D_ADDR_BORDER, .MaxLod = 1.0f,
        .BorderColor = {0.25f, 0.5f, 0.75f, 1.0f}};
    ULONG table[16] = {0}, desc[4], words[16] = {0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    CHECK(Ps4WddmSamplerNeedsBorderTable(&sampler));
    Ps4WddmBuildBorderSamplerDesc(&sampler, 3, table, desc);
    CHECK(desc[3] == 0xc0000003 && table[0] == 0 && table[12] == 0x3e800000 &&
          table[13] == 0x3f000000 && table[14] == 0x3f400000 && table[15] == 0x3f800000);
    sampler.AddressU = PS4_3D_ADDR_CLAMP;
    CHECK(!Ps4WddmSamplerNeedsBorderTable(&sampler));
    sampler.AddressW = PS4_3D_ADDR_BORDER;
    memset(sampler.BorderColor, 0, sizeof(sampler.BorderColor));
    CHECK(!Ps4WddmSamplerNeedsBorderTable(&sampler));
    Ps4WddmBuildBorderSamplerDesc(&sampler, 1, table, desc);
    CHECK(desc[3] == 0);
    sampler.BorderColor[3] = 0.5f;
    CHECK(Ps4WddmSamplerNeedsBorderTable(&sampler));
    Ps4WddmBuildBorderSamplerDesc(&sampler, 1, table, desc);
    CHECK(desc[3] == 0xc0000001 && table[7] == 0x3f000000 &&
          table[12] == 0x3e800000 && table[15] == 0x3f800000);

    Ps4WddmSetBorderTable(&ib, 0x031234568900ull, FALSE);
    CHECK(ib.Pos == 4 && words[0] == 0xc0026900 && words[1] == 0x20 &&
          words[2] == 0x12345689 && words[3] == 3);
    Ps4WddmSetBorderTable(&ib, 0x031234568900ull, TRUE);
    CHECK(ib.Pos == 10 && words[4] == 0xc0017900 && words[5] == 0x380 && words[6] == 0x12345689 &&
          words[7] == 0xc0017900 && words[8] == 0x381 && words[9] == 3);
}

static void TestSamplerAnisotropy(void)
{
    static const struct { ULONG max, ratio; } cases[] = {{1, 0}, {2, 1}, {7, 2}, {8, 3}, {15, 3}, {16, 4}};
    PS4_3D_SAMPLER_DESC samp = {
        .AddressU = PS4_3D_ADDR_CLAMP,
        .ComparisonFunc = PS4_3D_CMP_LESS_EQUAL,
        .MaxLod = 8.0f,
    };
    unsigned i;
    for (i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        ULONG desc[4], ratio = cases[i].ratio;
        samp.Flags = PS4_3D_SAMP_FILTER_LINEAR_MIN | PS4_3D_SAMP_FILTER_LINEAR_MAG |
                     PS4_3D_SAMP_FILTER_LINEAR_MIP | PS4_3D_SAMP_COMPARISON |
                     ((cases[i].max - 1) << PS4_3D_SAMP_ANISO_SHIFT);
        Ps4WddmBuildSamplerDesc(&samp, desc);
        CHECK(((desc[0] >> 9) & 7) == ratio);
        CHECK(((desc[0] >> 12) & 7) == 3); /* LESS_EQUAL */
        CHECK(((desc[0] >> 16) & 7) == (ratio >> 1));
        CHECK(((desc[0] >> 21) & 63) == ratio);
        CHECK(((desc[1] >> 12) & 0xfff) == 8 * 256);
        CHECK(((desc[1] >> 24) & 15) == (ratio ? ratio + 6 : 0));
        CHECK(((desc[2] >> 20) & 15) == (ratio ? 15 : 5));
        CHECK(((desc[2] >> 26) & 3) == 2); /* Linear mip filter */
    }
}

static void TestBcTiledSrv(void)
{
    PS4_WDDM_3D_CMD cmd = {.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_BC_1D,
                          .Op = PS4_3D_OP_DRAW};
    PS4_3D_SRV_BINDING srv = {.Format = PS4_3D_FMT_BC7_SRGB, .Width = 52, .Height = 36,
        .DepthOrArray = 1, .PitchBytes = 256, .Flags = PS4_3D_SRV_FLAG_BC_1D, .MipLevels = 1, .ByteSize = 4096};
    ULONGLONG span;
    ULONG desc[8], column, stride;

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span) && span == 4096);
    Ps4WddmBuildSrvDesc(0x20100, &srv, desc);
    CHECK(desc[0] == 0x201 && desc[1] == (9UL << 26 | 0x29UL << 20));
    CHECK(desc[2] == (35UL << 14 | 51UL) && ((desc[3] >> 20) & 31U) == 13);
    CHECK(desc[4] == (63UL << 13));
    srv.Flags |= PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_CUBE);
    srv.DepthOrArray = 6;
    srv.ByteSize = 6UL * 4096UL;
    CHECK(Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span) && span == srv.ByteSize);
    Ps4WddmBuildSrvDesc(0x20100, &srv, desc);
    CHECK(((desc[3] >> 28) & 15U) == CIK_SQ_RSRC_IMG_CUBE &&
          desc[4] == (63UL << 13) &&
          desc[5] == (5UL << 13));
    srv.Flags = PS4_3D_SRV_FLAG_BC_1D;
    srv.DepthOrArray = 1;
    srv.ByteSize = 4096;
    CHECK(Ps4Gfx7BcBlockOffset(1, 1, 256, 16) == 48);
    CHECK(Ps4Gfx7BcBlockOffset(7, 7, 256, 16) == 1008);
    CHECK(Ps4Gfx7BcBlockOffset(8, 0, 256, 16) == 1024);
    CHECK(Ps4Gfx7BcBlockOffset(0, 8, 256, 16) == 2048);
    CHECK(Ps4Gfx7BcColumnBase(10, 9, 256, 16, TRUE, &column, &stride) == 3072);
    CHECK(column == 6 && stride == 1024);
    CHECK(Ps4Gfx7BcColumnBase(10, 9, 1024, 16, FALSE, &column, &stride) == 9344);
    CHECK(column == 2 && stride == 128);

    srv.ByteSize -= 16;
    CHECK(!Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    srv.ByteSize += 16;
    srv.Flags |= PS4_3D_SRV_FLAG_BUFFER;
    CHECK(!Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    srv.Flags = PS4_3D_SRV_FLAG_BC_1D;
    cmd.Op = PS4_3D_OP_DISPATCH;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS | PS4_WDDM_3D_CMD_VERSION_BC_1D;
    CHECK(PS4_WDDM_3D_CMD_HAS_CS_COUNTERS(&cmd) && Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    srv.Format = PS4_3D_FMT_BC1_UNORM;
    CHECK(!Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    srv.PitchBytes = 128;
    srv.ByteSize = 2048;
    CHECK(Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span) && span == 2048);
    Ps4WddmBuildSrvDesc(0x20100, &srv, desc);
    CHECK(desc[1] == (0x23UL << 20) && desc[4] == (63UL << 13));
    CHECK(Ps4Gfx7BcColumnBase(10, 9, 128, 8, TRUE, &column, &stride) == 1536);
    CHECK(column == 6 && stride == 512);
    srv.Format = PS4_3D_FMT_R32G32_UINT;
    CHECK(!Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    srv.Format = PS4_3D_FMT_BC1_UNORM;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_CS_COUNTERS;
    CHECK(!Ps4Gfx3dBcTiledSrvSpan(&cmd, &srv, &span));
    cmd.Op = PS4_3D_OP_BO_PROG_DRAW;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_BC_1D;
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
}

static void TestLuminanceSrv(void)
{
    PS4_3D_SRV_BINDING srv = {
        .Format = PS4_3D_FMT_R8_UNORM,
        .Width = 33,
        .Height = 33,
        .DepthOrArray = 1,
        .PitchBytes = 64,
        .ByteSize = 64 * 33,
        .MipLevels = 1,
        .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D),
    };
    ULONG desc[8], x, y, z;

    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    x = desc[3] & 7UL;
    y = (desc[3] >> 3) & 7UL;
    z = (desc[3] >> 6) & 7UL;
    CHECK(y != x || z != x);

    srv.Flags |= PS4_3D_SRV_FLAG_LUMINANCE;
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    x = desc[3] & 7UL;
    y = (desc[3] >> 3) & 7UL;
    z = (desc[3] >> 6) & 7UL;
    CHECK(y == x && z == x);
}

static void TestV11PointGs(void)
{
    PS4_WDDM_3D_CMD cmd = {0};
    PS4_WDDM_3D_ADDRS addrs = {0};
    BOOLEAN write, dsv;
    ULONG words[512], table[PS4_3D_VS_TBL_SIZE / sizeof(ULONG)] = {0};
    PS4_IB_BUILDER ib = {.Base = words, .MaxDwords = RTL_NUMBER_OF(words)};

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_POINT_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.RtvAddress = 0x100000ULL;
    cmd.Vs.CodeAddress = 0x100ULL;
    cmd.Vs.CodeSizeBytes = 256;
    cmd.Ps.CodeAddress = 0x200ULL;
    cmd.Ps.CodeSizeBytes = 128;
    cmd.Topology = PS4_3D_TOPO_POINTLIST;
    cmd.VertexOrIndexCount = 1;
    cmd.InstanceCount = 1;
    cmd.PointGs.Gs.CodeAddress = 0x100ULL;
    cmd.PointGs.Gs.CodeSizeBytes = 256;
    cmd.PointGs.GsCopyVs.CodeAddress = 0x200ULL;
    cmd.PointGs.GsCopyVs.CodeSizeBytes = 128;
    cmd.PointGs.RingAddress = 0x100000ULL;
    cmd.PointGs.EsItemDwords = 5;
    cmd.PointGs.GsVertexDwords = 5;
    cmd.PointGs.MaxVertices = 16;
    cmd.PointGs.RingBytes = 2785280;
    cmd.PointGs.InputVertices = 1;

    CHECK(sizeof(cmd) == 4376 && PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) &&
          Ps4WddmValidPointGsDraw(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_INDEXED;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.DrawFlags &= ~PS4_3D_DRAW_INDEXED;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    CHECK(PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd) && Ps4WddmValidPointGsDraw(&cmd));
    cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR;
    CHECK(PS4_3D_POINT_GS_CODE_PATCH_OFFSET < sizeof(cmd) &&
          Ps4IsValid3dPatchSlot(&cmd, PS4_3D_POINT_GS_CODE_PATCH_OFFSET, &write, &dsv) &&
          !write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_POINT_GS_COPY_CODE_PATCH_OFFSET, &write, &dsv) &&
          !write && !dsv);
    CHECK(Ps4IsValid3dPatchSlot(&cmd, PS4_3D_POINT_GS_RING_PATCH_OFFSET, &write, &dsv) &&
          write && !dsv);
    addrs.VsCode = 0x1000ULL;
    addrs.PsCode = 0x2000ULL;
    addrs.GsCode = 0x3000ULL;
    addrs.GsCopyVsCode = 0x4000ULL;
    addrs.PointGsRing = 0x800000ULL;
    CHECK(Ps4Gfx3dEmitPointGsDraw(&ib, &cmd, &addrs, 0ULL, 0x500000000ULL, table));
    CHECK(ib.Pos != 0UL && table[PS4_3D_VS_SO_DESC_OFFSET / sizeof(ULONG)] != 0UL);
    CHECK(ReadPm4Register(&ib, PM4_SET_SH_REG, 0xC7) == PS4_GCN_RSRC3_CU_EN_ALL &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0x87) == PS4_GCN_RSRC3_CU_EN_ALL);
    /* The vertex shader runs as ES with its own copy of the 16 user SGPRs. */
    cmd.Vs.PgmRsrc1 = 0x2c0041UL;
    cmd.DrawFlags |= PS4_3D_DRAW_VS_INSTANCED | PS4_3D_DRAW_INDEXED;
    cmd.BaseVertexLocation = 7;
    cmd.StartInstanceLocation = 9;
    cmd.Vbs[3].Stride = 28;
    table[PS4_3D_VS_TBL_CB_OFFSET / sizeof(ULONG)] = 0x11UL;
    table[PS4_3D_VS_TBL_VB_OFFSET / sizeof(ULONG) + 3] = 0x22UL;
    ib.Pos = 0;
    Ps4WddmEmitVertexStage(&ib, &cmd, &addrs, mmSPI_SHADER_PGM_LO_ES, 0x500000100ULL, table);
    CHECK(ReadPm4Register(&ib, PM4_SET_SH_REG, 0xC8) == 0x10 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xCA) == 0x32c0041UL &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xCB) == 32 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xCC) == 0x100 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xCD) == 5 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xCE) == 0x11 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xD5) == 0x22 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xD6) == 7 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xD7) == 9 &&
          ReadPm4Register(&ib, PM4_SET_SH_REG, 0xDB) == 28);
    cmd.DrawFlags &= ~(PS4_3D_DRAW_VS_INSTANCED | PS4_3D_DRAW_INDEXED);
    cmd.StartInstanceLocation = 0;
    cmd.PointGs.OutputPrimitive = 3;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.OutputPrimitive = 0;
    cmd.DsvAddress = 0x200000ULL;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.Layers = 2;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.OutputFlags = PS4_3D_GS_WRITES_LAYER;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.Layers = PS4_3D_MAX_LAYERS + 1;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.Layers = 2;
    cmd.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.DsvFormat = PS4_3D_FMT_D32_FLOAT;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH;
    cmd.PointGs.OutputFlags = 0x8000;
    cmd.PointGs.Layers = 0;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.OutputFlags = PS4_3D_GS_WRITES_VIEWPORT;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    cmd.DrawFlags |= PS4_3D_DRAW_Y_UP;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.DrawFlags &= ~PS4_3D_DRAW_Y_UP;
    cmd.PointGs.OutputFlags = 0;
    cmd.DsvAddress = 0ULL;
    /* The pixel side is independent of the geometry stages: depth export,
     * occlusion counting, predication, no color target and no pixel shader. */
    cmd.DrawFlags |= PS4_3D_DRAW_PS_DEPTH_EXPORT | PS4_3D_DRAW_OCCLUSION;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    cmd.RtvAddress = 0ULL;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.DrawFlags &= ~(PS4_3D_DRAW_PS_DEPTH_EXPORT | PS4_3D_DRAW_OCCLUSION);
    cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    cmd.Ps.CodeAddress = 0ULL;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.Ps.CodeSizeBytes = 0;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.RtvAddress = 0x100000ULL;
    cmd.Ps.CodeAddress = 0x200ULL;
    cmd.Ps.CodeSizeBytes = 128;

    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    cmd.Topology = PS4_3D_TOPO_LINELIST;
    cmd.VertexOrIndexCount = 2;
    cmd.PointGs.InputVertices = 2;
    cmd.PointGs.RingBytes = 2949120;
    CHECK(PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd) &&
          PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) &&
          Ps4WddmValidPointGsDraw(&cmd));
    ib.Pos = 0;
    RtlZeroMemory(table, sizeof(table));
    CHECK(Ps4Gfx3dEmitPointGsDraw(&ib, &cmd, &addrs, 0ULL, 0x500000000ULL, table));
    CHECK(ReadPm4Register(&ib, 0x79, 0x240) == 0x500 &&
          ReadPm4Register(&ib, 0x79, 0x241) == 0x2800);
    cmd.Topology = PS4_3D_TOPO_LINESTRIP;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.Topology = PS4_3D_TOPO_TRILIST;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.VertexOrIndexCount = 3;
    cmd.PointGs.InputVertices = 3;
    cmd.PointGs.RingBytes = 3112960;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.Topology = PS4_3D_TOPO_TRISTRIP;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.Topology = PS4_3D_TOPO_TRILIST_ADJ;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.Topology = PS4_3D_TOPO_TRILIST;
    cmd.PointGs.InputVertices = 2;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.PointGs.InputVertices = 3;
    cmd.InstanceCount = 2;
    cmd.StartInstanceLocation = 5;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.StartInstanceLocation = 0;
    cmd.InstanceCount = 0;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.VertexOrIndexCount = 0;
    cmd.DrawFlags |= PS4_3D_DRAW_INDIRECT;
    CHECK(Ps4WddmValidPointGsDraw(&cmd));
    cmd.DrawFlags &= ~PS4_3D_DRAW_INDIRECT;
    cmd.InstanceCount = 1;
    CHECK(!Ps4WddmValidPointGsDraw(&cmd));
    cmd.VertexOrIndexCount = 3;

    /* s[8:9] and the bindings map exist only with ten GS user SGPRs. */
    {
        UCHAR vs_table[PS4_3D_VS_TBL_SIZE], ps_table[PS4_3D_PS_TBL_SIZE], gs_table[PS4_3D_PS_TBL_SIZE];
        PS4_3D_GS_BINDING_MAP *map = &cmd.GsBindings;

        CHECK(sizeof(*map) == 48 && !Ps4WddmDrawUsesGsTable(&cmd));
        ib.Pos = 0;
        CHECK(!Ps4Gfx3dEmitPointGsDraw(&ib, &cmd, &addrs, 0x500000B00ULL, 0x500000000ULL, table));
        cmd.PointGs.Gs.PgmRsrc2 = PS4_3D_GS_TABLE_USER_SGPRS << 1;
        CHECK(Ps4WddmDrawUsesGsTable(&cmd) && Ps4WddmValidPointGsDraw(&cmd));
        ib.Pos = 0;
        CHECK(!Ps4Gfx3dEmitPointGsDraw(&ib, &cmd, &addrs, 0ULL, 0x500000000ULL, table));
        ib.Pos = 0;
        CHECK(Ps4Gfx3dEmitPointGsDraw(&ib, &cmd, &addrs, 0x500000B00ULL, 0x500000000ULL, table));
        CHECK(ReadPm4Register(&ib, PM4_SET_SH_REG, 0x8B) == PS4_3D_GS_TABLE_USER_SGPRS << 1 &&
              ReadPm4Register(&ib, PM4_SET_SH_REG, 0x94) == 0xB00 &&
              ReadPm4Register(&ib, PM4_SET_SH_REG, 0x95) == 5);

        for (ULONG i = 0; i < sizeof(vs_table); ++i)
            vs_table[i] = (UCHAR)(i / 16);
        for (ULONG i = 0; i < sizeof(ps_table); ++i)
            ps_table[i] = (UCHAR)(0x80 + i / 16);
        RtlFillMemory(map, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved), PS4_3D_GS_BINDING_UNUSED);
        map->Cbs[0] = 1;
        map->Cbs[4] = 5;
        map->Cbs[13] = PS4_3D_MAX_VS_CBS + 4;
        map->Samplers[0] = 2;
        map->Samplers[15] = PS4_3D_MAX_PS_SAMPLERS + 3;
        map->Srvs[0] = 15;
        map->Srvs[8] = 1;
        CHECK(Ps4WddmValidPointGsDraw(&cmd));
        Ps4WddmBuildMappedTable(map, vs_table, ps_table, FALSE, gs_table);
        CHECK(gs_table[0x000] == 0x01 && gs_table[0x010] == 0 && gs_table[0x200] == 0x0C &&
              gs_table[0x290] == 0xA0);
        CHECK(gs_table[0x140] == 0x17 && gs_table[0x350] == 0x97);
        CHECK(gs_table[0x040] == 0xC4 && gs_table[0x05F] == 0xC5 && gs_table[0x180] == 0xCD);
        CHECK(gs_table[0x360] == 0x86 && gs_table[0x460] == 0x99);
        {
            /* A domain shader: CBs and samplers in the places of a VS table. */
            UCHAR ds_table[PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_TBL_SIZE];

            Ps4WddmBuildMappedTable(map, vs_table, ps_table, TRUE, ds_table);
            CHECK(ds_table[0x000] == 0x01 && ds_table[0x010] == 0 && ds_table[0x0B0] == 0x0C &&
                  ds_table[0x140] == 0xA0);
            CHECK(ds_table[0x150] == 0x17 && ds_table[0x240] == 0x97);
            CHECK(ds_table[0x340] == 0xC4 && ds_table[0x480] == 0xCD);
            CHECK(ds_table[0x660] == 0x86 && ds_table[0x760] == 0x99 && !ds_table[0x300]);
        }

        map->Cbs[1] = PS4_3D_MAX_VS_CBS + PS4_3D_MAX_PS_CBS;
        CHECK(!Ps4WddmValidPointGsDraw(&cmd));
        map->Cbs[1] = PS4_3D_GS_BINDING_UNUSED;
        map->Samplers[1] = 2 * PS4_3D_MAX_PS_SAMPLERS;
        CHECK(!Ps4WddmValidPointGsDraw(&cmd));
        map->Samplers[1] = PS4_3D_GS_BINDING_UNUSED;
        map->Srvs[1] = PS4_3D_MAX_PS_SRVS;
        CHECK(!Ps4WddmValidPointGsDraw(&cmd));
        map->Srvs[1] = PS4_3D_GS_BINDING_UNUSED;
        map->Reserved[1] = 1;
        CHECK(!Ps4WddmValidPointGsDraw(&cmd));
        map->Reserved[1] = 0;
        cmd.Version = PS4_WDDM_3D_CMD_VERSION_POINT_GS;
        cmd.PointGs.InputVertices = 1;
        cmd.Topology = PS4_3D_TOPO_POINTLIST;
        cmd.PointGs.RingBytes = 2785280;
        CHECK(!Ps4WddmValidPointGsDraw(&cmd));
        cmd.PointGs.Gs.PgmRsrc2 = 16;
        CHECK(Ps4WddmValidPointGsDraw(&cmd));
    }

    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.PointGs.Gs.CodeAddress && !cmd.PointGs.GsCopyVs.CodeAddress &&
          !cmd.PointGs.RingAddress);
}

/* A v18 record with the addresses of the mock translation. */
static PS4_WDDM_3D_CMD TessRecord(ULONG inputs, ULONG outputs, ULONG domain, ULONG partition, ULONG topology)
{
    PS4_WDDM_3D_CMD cmd = {0};

    cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    cmd.Size = sizeof(cmd);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Topology = PS4_3D_TOPO_PATCHLIST;
    cmd.VertexOrIndexCount = 5 * inputs;
    cmd.InstanceCount = 1;
    cmd.Vs = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10000, .CodeSizeBytes = 64, .PgmRsrc2 = 0x20};
    cmd.Ps = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10100, .CodeSizeBytes = 64};
    cmd.Tess.Hs = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10200, .CodeSizeBytes = 0x180, .PgmRsrc2 = 0xa0};
    cmd.Tess.Ds = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10400, .CodeSizeBytes = 0x280,
                                          .PgmRsrc1 = 2UL << 24, .PgmRsrc2 = 0xa0};
    cmd.Tess.RingAddress = 0x40000100;
    cmd.Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    cmd.Tess.Config = Ps4WddmTessConfig(domain, partition, topology, inputs, outputs);
    cmd.Tess.LdsBytesPerPatch = cmd.Tess.OffchipBytesPerPatch = 256;
    return cmd;
}

static void TestV18Tess(void)
{
    const PS4_WDDM_3D_CMD base = TessRecord(4, 16, 3, 1, 3);
    PS4_WDDM_3D_CMD cmd = base;
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_GFX3D_STATE gfx3d = {0}, *const old_gfx3d = FixtureDma->Gfx3d;
    BOOLEAN write, dsv;
    ULONGLONG span;
    ULONG i, accepted = 0;

    CHECK(sizeof(cmd) == 4376 && sizeof(cmd.Tess) <= sizeof(cmd.VsSrvs));
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_TESS(&cmd) &&
          !PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd));
    CHECK(Ps4WddmRecordSize(&cmd, sizeof(cmd)) == sizeof(cmd) && !Ps4WddmRecordSize(&cmd, sizeof(cmd) - 1));

    /* Every value of the configuration field by field, then its unused bits. */
    for (i = 0; i < 1UL << 24; ++i)
    {
        const ULONG domain = i & 15, partition = i >> 4 & 15, topology = i >> 8 & 15;
        const ULONG inputs = i >> 12 & 63, outputs = i >> 18 & 63;
        const BOOLEAN valid = domain >= 1 && domain <= 3 && partition >= 1 && partition <= 4 &&
            (topology == 1 || (domain == 1 ? topology == 2 : topology == 3 || topology == 4)) &&
            inputs >= 1 && inputs <= 32 && outputs >= 1 && outputs <= 32;
        cmd.Tess.Config = i;
        cmd.VertexOrIndexCount = 3 * (inputs ? inputs : 1);
        if (!!Ps4WddmValidTessDraw(&cmd) != valid)
            CHECK(!"tessellation configuration");
        accepted += valid;
    }
    CHECK(accepted == (2 + 3 + 3) * 4 * 32 * 32);
    CHECK(Ps4WddmTessConfig(3, 1, 3, 4, 16) == base.Tess.Config);

#define REJECT(change) do { cmd = base; CHECK(Ps4WddmValidTessDraw(&cmd)); change; \
    CHECK(!Ps4WddmValidTessDraw(&cmd)); } while (0)
    /* Conflicts that the miniport also refuses before it has any address. */
#define REJECT_SHAPE(change) do { REJECT(change); CHECK(!Ps4WddmValidTessDrawShape(&cmd, FALSE)); } while (0)
    for (i = 24; i < 32; ++i)
        REJECT_SHAPE(cmd.Tess.Config |= 1UL << i);
    for (i = 0; i <= PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT; ++i)
        REJECT_SHAPE(cmd.Version = i);
    for (i = 0; i < PS4_3D_TOPO_PATCHLIST; ++i)
        REJECT_SHAPE(cmd.Topology = i);
    REJECT_SHAPE(cmd.Op = PS4_3D_OP_DISPATCH);
    REJECT_SHAPE(cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID);
    REJECT_SHAPE(cmd.VertexOrIndexCount = 0);
    REJECT_SHAPE(cmd.VertexOrIndexCount = 21);
    REJECT_SHAPE(cmd.InstanceCount = 0);
    REJECT_SHAPE(cmd.DrawFlags = PS4_3D_DRAW_INDEX_32BIT);
    REJECT_SHAPE(cmd.DrawFlags = PS4_3D_DRAW_SO_STATS);
    REJECT_SHAPE(cmd.Tess.Flags = 2); /* The old HS and DS tables. */
    REJECT_SHAPE(cmd.Tess.Flags = 4);
    REJECT_SHAPE(cmd.Tess.Flags = PS4_3D_TESS_VOLUME_MIPS << 1);
    REJECT_SHAPE(cmd.Tess.Hs.Bindings.Cbs[0] = 1);
    REJECT_SHAPE(cmd.Tess.Ds.Bindings.Reserved[1] = 1);
    REJECT_SHAPE((cmd.Tess.Flags = PS4_3D_TESS_HS_TABLE, cmd.Tess.Hs.Bindings.Samplers[15] = 32));
    REJECT_SHAPE((cmd.Tess.Flags = PS4_3D_TESS_DS_TABLE, cmd.Tess.Ds.Bindings.Cbs[13] = 28));
    REJECT_SHAPE((cmd.Tess.Flags = PS4_3D_TESS_DS_TABLE, cmd.Tess.Ds.Bindings.Srvs[0] = 16));
    REJECT_SHAPE(cmd.Tess.Reserved = 1);
    REJECT_SHAPE(cmd.Tess.LdsBytesPerPatch = 32769);
    REJECT_SHAPE(cmd.Tess.OffchipBytesPerPatch = 32769);
    REJECT_SHAPE(cmd.Tess.RingBytes -= 4);
    REJECT_SHAPE(cmd.Tess.RingBytes += 4);
    REJECT_SHAPE(cmd.Vs.CodeSizeBytes = 0);
    REJECT_SHAPE(cmd.Tess.Hs.CodeSizeBytes = 0);
    REJECT_SHAPE(cmd.Tess.Ds.CodeSizeBytes = 0);
    REJECT_SHAPE(cmd.Vs.PgmRsrc2 |= 1UL << 7);
    REJECT_SHAPE(cmd.Vs.PgmRsrc2 |= 1UL << 15);
    REJECT_SHAPE(cmd.Tess.Hs.PgmRsrc2 = 0x20);
    REJECT_SHAPE(cmd.Tess.Ds.PgmRsrc2 = 0x90);
    REJECT_SHAPE(cmd.Tess.Ds.PgmRsrc1 = 1UL << 24);
    REJECT(cmd.Vs.CodeAddress = 0);
    REJECT(cmd.Tess.Hs.CodeAddress = 0);
    REJECT(cmd.Tess.Ds.CodeAddress = 0);
    REJECT(cmd.Tess.RingAddress = 0);
    REJECT(cmd.Ps.CodeAddress = 0);
#undef REJECT_SHAPE
#undef REJECT
    cmd = base;
    CHECK(!PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
    cmd.Tess.Flags = PS4_3D_TESS_VOLUME_MIPS;
    CHECK(PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd) && Ps4WddmValidTessDraw(&cmd));
    /* Instanced, indexed and indirect draws. */
    cmd = base;
    cmd.InstanceCount = 1000;
    cmd.StartInstanceLocation = 7;
    CHECK(Ps4WddmValidTessDraw(&cmd));
    cmd.DrawFlags = PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_VS_INSTANCED;
    CHECK(!Ps4WddmValidTessDraw(&cmd) && Ps4WddmValidTessDrawShape(&cmd, FALSE));
    cmd.IndexBufferAddress = 0x10000;
    CHECK(Ps4WddmValidTessDraw(&cmd));
    cmd.DrawFlags |= PS4_3D_DRAW_INDEX_32BIT;
    CHECK(Ps4WddmValidTessDraw(&cmd));
    cmd.VertexOrIndexCount = 21;
    CHECK(!Ps4WddmValidTessDraw(&cmd));
    /* The record does not know the counts of an indirect draw. */
    cmd.DrawFlags |= PS4_3D_DRAW_INDIRECT;
    cmd.VertexOrIndexCount = cmd.InstanceCount = 0;
    cmd.IndirectBufferByteSize = 20;
    CHECK(!Ps4WddmValidTessDraw(&cmd) && Ps4WddmValidTessDrawShape(&cmd, FALSE));
    cmd.IndirectBufferAddress = 0x10000;
    CHECK(Ps4WddmValidTessDraw(&cmd));
    cmd.IndirectBufferByteSize = 16;
    CHECK(!Ps4WddmValidTessDraw(&cmd) && !Ps4WddmValidTessDrawShape(&cmd, FALSE));
    cmd.DrawFlags = PS4_3D_DRAW_INDIRECT;
    cmd.IndexBufferAddress = 0;
    CHECK(Ps4WddmValidTessDraw(&cmd));
    cmd.IndirectBufferByteSize = 12;
    CHECK(!Ps4WddmValidTessDraw(&cmd) && !Ps4WddmValidTessDrawShape(&cmd, FALSE));

    /* State that a tessellation draw shares with the other draws. */
    cmd = base;
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS | PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS |
                   PS4_WDDM_3D_CMD_VERSION_PREDICATE | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS |
                   PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES | PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP |
                   PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL | PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS;
    cmd.DrawFlags = PS4_3D_DRAW_OCCLUSION | PS4_3D_DRAW_WIREFRAME;
    cmd.Tess.Flags = PS4_3D_TESS_USES_PRIMITIVE_ID;
    cmd.Ps.CodeAddress = cmd.Ps.CodeSizeBytes = 0; /* Depth only. */
    CHECK(Ps4WddmValidTessDraw(&cmd));

    /* Of the bytes that other layouts use, only the three addresses are patch slots. */
    cmd = base;
    for (i = 0; i < sizeof(cmd); i += 4)
    {
        const BOOLEAN ring = i == PS4_3D_TESS_RING_PATCH_OFFSET(&cmd);
        const BOOLEAN code = i == PS4_3D_TESS_HS_PATCH_OFFSET(&cmd) || i == PS4_3D_TESS_DS_PATCH_OFFSET(&cmd);
        const BOOLEAN valid = Ps4IsValid3dPatchSlot(&cmd, i, &write, &dsv);

        if (i >= FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs) && i < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs))
            CHECK(valid == (ring || code) && (!valid || (write == ring && !dsv)));
        CHECK(Ps4TessPatchSpan(&cmd, i, &span) == (ring || code));
        CHECK(span == (ring ? PS4_GFX7_TESS_RING_BYTES : i == PS4_3D_TESS_HS_PATCH_OFFSET(&cmd) ? 0x180 :
                       i == PS4_3D_TESS_DS_PATCH_OFFSET(&cmd) ? 0x280 : 0));
    }
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, Vs.CodeAddress), &write, &dsv) && !write);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress), &write, &dsv));
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress), &write, &dsv));
    cmd.DrawFlags = PS4_3D_DRAW_INDEXED;
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress), &write, &dsv) && !write);
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress), &write, &dsv));
    cmd.DrawFlags = PS4_3D_DRAW_INDIRECT;
    CHECK(!Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndexBufferAddress), &write, &dsv));
    CHECK(Ps4IsValid3dPatchSlot(&cmd, FIELD_OFFSET(PS4_WDDM_3D_CMD, IndirectBufferAddress), &write, &dsv) && !write);
    cmd.Version = 12UL; /* The old triangle patch. */
    CHECK(!PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(!Ps4TessPatchSpan(&cmd, PS4_3D_TESS_RING_PATCH_OFFSET(&cmd), &span));

    /* Forged addresses do not survive, and nothing else changes. */
    cmd = base;
    Ps4Zero3dCmdAddresses(&cmd);
    CHECK(!cmd.Vs.CodeAddress && !cmd.Tess.Hs.CodeAddress && !cmd.Tess.Ds.CodeAddress && !cmd.Tess.RingAddress);
    CHECK(Ps4WddmValidTessDrawShape(&cmd, FALSE) && !Ps4WddmValidTessDraw(&cmd));
    cmd.Vs.CodeAddress = base.Vs.CodeAddress;
    cmd.Ps.CodeAddress = base.Ps.CodeAddress;
    cmd.Tess.Hs.CodeAddress = base.Tess.Hs.CodeAddress;
    cmd.Tess.Ds.CodeAddress = base.Tess.Ds.CodeAddress;
    cmd.Tess.RingAddress = base.Tess.RingAddress;
    CHECK(!memcmp(&cmd, &base, sizeof(cmd)));

    FixtureDma->Gfx3d = &gfx3d;
    CHECK(!Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    gfx3d.TessProbePassed = TRUE;
    CHECK(Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    CHECK(addrs.TessHsCode == 0x20200 && addrs.TessDsCode == 0x20400 && addrs.TessRing == 0x80000100);
    cmd.Tess.Hs.CodeAddress += 0x80;
    CHECK(!Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    cmd = base;
    cmd.Tess.RingAddress += 0x80;
    CHECK(!Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    cmd.Tess.RingAddress = 0x41000000 - PS4_GFX7_TESS_RING_BYTES + 0x100; /* The end is outside. */
    CHECK(!Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    cmd = base;
    cmd.Tess.Ds.CodeAddress = 0x13f00;
    CHECK(!Ps4WddmTranslateTess(FixtureDma, &cmd, &addrs));
    FixtureDma->Gfx3d = old_gfx3d;
}

/* The v18 patch with geometry stages (v19), or stream output with or without them (v20). */
static PS4_WDDM_3D_CMD TessGsRecord(ULONG version, BOOLEAN geometry)
{
    PS4_WDDM_3D_CMD cmd = TessRecord(4, 16, 3, 1, 3);
    const PS4_3D_TESS_DRAW tess = cmd.Tess;
    PS4_3D_POINT_GS_DRAW *gs = &cmd.PointGs;
    ULONG es_gs, gs_vs;

    memset(&cmd.Tess, 0, sizeof(cmd.Tess));
    cmd.Version = version;
    cmd.TessGs.Tess = tess;
    if (version == PS4_WDDM_3D_CMD_VERSION_TESS_SO)
    {
        gs = &cmd.GsSo.Geometry;
        cmd.GsSo.GeometryPresent = geometry;
        cmd.GsSo.Targets[1] = (PS4_3D_SO_TARGET){.BufferAddress = 0x10000, .CursorAddress = 0x10800,
            .BufferBytes = 1536, .StrideBytes = 16, .Enabled = 1};
        if (geometry)
            cmd.GsSo.Streams[1] = 1;
        else
            cmd.TessGs.Tess.Ds.PgmRsrc2 |= PS4_3D_VS_RSRC2_SO_BITS;
    }
    if (geometry)
    {
        gs->Gs = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10800, .CodeSizeBytes = 256, .PgmRsrc2 = 32};
        gs->GsCopyVs = (PS4_3D_SHADER_BINDING){.CodeAddress = 0x10900, .CodeSizeBytes = 256,
            .PgmRsrc2 = version == PS4_WDDM_3D_CMD_VERSION_TESS_SO ?
                PS4_3D_GS_COPY_VS_SO_USER_SGPRS << 1 | PS4_3D_VS_RSRC2_SO_BITS : PS4_3D_GS_COPY_VS_USER_SGPRS << 1};
        gs->InputVertices = gs->MaxVertices = 3;
        gs->EsItemDwords = gs->GsVertexDwords = 8;
        gs->OutputPrimitive = 2;
        CHECK(Ps4WddmGeometryGsRingSizes(3, 8, 8, 3, &es_gs, &gs_vs, &gs->RingBytes));
        gs->RingAddress = 0x40000100;
    }
    return cmd;
}

static void TestTessGeometry(void)
{
    const PS4_WDDM_3D_CMD records[] = {
        TessGsRecord(PS4_WDDM_3D_CMD_VERSION_TESS_GS, TRUE),
        TessGsRecord(PS4_WDDM_3D_CMD_VERSION_TESS_SO, TRUE),
        TessGsRecord(PS4_WDDM_3D_CMD_VERSION_TESS_SO, FALSE),
    };
    PS4_GFX3D_STATE gfx3d = {0}, *const old_gfx3d = FixtureDma->Gfx3d;
    ULONG k, i;

    FixtureDma->Gfx3d = &gfx3d;
    for (k = 0; k < RTL_NUMBER_OF(records); ++k)
    {
        const PS4_WDDM_3D_CMD base = records[k];
        const BOOLEAN so = k != 0, gs = k != 2;
        PS4_WDDM_3D_CMD cmd = base;
        PS4_WDDM_3D_ADDRS addrs = {0};
        BOOLEAN write, dsv;
        ULONGLONG span;
        ULONG slots = 0, es_gs, gs_vs;
#define VALID(cmd) (Ps4WddmValidTessDraw(cmd) && (so ? Ps4WddmValidSoDraw(cmd) : Ps4WddmValidPointGsDraw(cmd)))
#define REJECT(change) do { cmd = base; change; CHECK(!VALID(&cmd)); } while (0)

        CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd) && PS4_WDDM_3D_CMD_HAS_TESS(&cmd));
        CHECK(!!PS4_WDDM_3D_CMD_HAS_SO(&cmd) == so && !!PS4_WDDM_3D_CMD_HAS_GS_SO(&cmd) == so);
        CHECK(!!PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd) == !so && !!Ps4WddmTessHasGs(&cmd) == gs);
        CHECK(Ps4WddmTess(&cmd) == &cmd.TessGs.Tess && Ps4WddmTessMutable(&cmd) == &cmd.TessGs.Tess);
        CHECK(VALID(&cmd));
        cmd.VertexOrIndexCount = 21;
        CHECK(!VALID(&cmd));

        REJECT(cmd.Topology = PS4_3D_TOPO_TRILIST);
        REJECT(cmd.Version |= PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID);
        REJECT(cmd.TessGs.Tess.Ds.PgmRsrc2 ^= PS4_3D_VS_RSRC2_SO_BITS);
        REJECT(cmd.TessGs.Tess.Ds.PgmRsrc2 ^= 1UL << 9);
        REJECT(cmd.TessGs.Tess.Hs.CodeAddress = 0);
        REJECT(cmd.TessGs.Tess.RingAddress = 0);
        if (gs)
        {
            /* The GS takes what the tessellator makes. */
            for (i = 1; i <= 6; ++i)
            {
                cmd = base;
                if (so)
                    cmd.GsSo.Geometry.InputVertices = i;
                else
                    cmd.PointGs.InputVertices = i;
                CHECK(!!VALID(&cmd) == (i == 3));
            }
            REJECT(cmd.TessGs.Tess.Config = Ps4WddmTessConfig(3, 1, 1, 4, 16));
            (so ? &cmd.GsSo.Geometry : &cmd.PointGs)->InputVertices = 1;
            CHECK(Ps4WddmGeometryGsRingSizes(1, 8, 8, 3, &es_gs, &gs_vs,
                                             so ? &cmd.GsSo.Geometry.RingBytes : &cmd.PointGs.RingBytes));
            CHECK(VALID(&cmd));
        }

        /* Exactly the addresses of both parts are patch slots. */
        cmd = base;
        for (i = FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs); i < FIELD_OFFSET(PS4_WDDM_3D_CMD, ExtendedVbs); i += 4)
        {
            const BOOLEAN ring = i == PS4_3D_TESS_RING_PATCH_OFFSET(&cmd);
            const BOOLEAN code = i == PS4_3D_TESS_HS_PATCH_OFFSET(&cmd) || i == PS4_3D_TESS_DS_PATCH_OFFSET(&cmd);
            const BOOLEAN valid = Ps4IsValid3dPatchSlot(&cmd, i, &write, &dsv);

            CHECK(Ps4TessPatchSpan(&cmd, i, &span) == (ring || code));
            if (ring || code)
                CHECK(valid && write == ring && !dsv);
            slots += valid;
        }
        /* HS, DS and ring; GS, copy VS and ring; buffer and cursor. */
        CHECK(slots == (gs ? 6UL : 3UL) + (so ? 2UL : 0UL));

        Ps4Zero3dCmdAddresses(&cmd);
        CHECK(!cmd.TessGs.Tess.Hs.CodeAddress && !cmd.TessGs.Tess.Ds.CodeAddress && !cmd.TessGs.Tess.RingAddress);
        CHECK(!cmd.PointGs.Gs.CodeAddress || so);
        CHECK(!so || (!cmd.GsSo.Targets[1].BufferAddress && !cmd.GsSo.Geometry.RingAddress));
        CHECK(Ps4WddmValidTessDrawShape(&cmd, FALSE) && cmd.TessGs.Tess.Config == base.TessGs.Tess.Config);

        /* The probe of plain tessellation is not enough. */
        gfx3d.TessProbePassed = TRUE;
        gfx3d.TessGsProbePassed = FALSE;
        CHECK(!Ps4WddmTranslateTess(FixtureDma, &base, &addrs));
        gfx3d.TessGsProbePassed = TRUE;
        CHECK(Ps4WddmTranslateTess(FixtureDma, &base, &addrs));
        CHECK(addrs.TessHsCode == 0x20200 && addrs.TessDsCode == 0x20400 && addrs.TessRing == 0x80000100);
        gfx3d.TessProbePassed = FALSE;
        CHECK(!Ps4WddmTranslateTess(FixtureDma, &base, &addrs));
#undef VALID
#undef REJECT
    }
    FixtureDma->Gfx3d = old_gfx3d;
}

/* Patches with the parts of other layouts: where they lie and which addresses they take. */
static void TestTessLayouts(void)
{
    static const struct
    {
        ULONG Version, Slots; /* Patch slots from Cs to the end of the record. */
        BOOLEAN Mrt, Gs, DrawAuto;
    } layouts[] = {
        {PS4_WDDM_3D_CMD_VERSION_TESS_MRT, 3 + 7, TRUE, FALSE, FALSE},
        {PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT, 3 + 7 + 3, TRUE, TRUE, FALSE},
        {PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO, 3 + 1, FALSE, FALSE, TRUE},
    };
    PS4_GFX3D_STATE gfx3d = {.TessProbePassed = TRUE}, *const old_gfx3d = FixtureDma->Gfx3d;
    ULONG k, i;

    FixtureDma->Gfx3d = &gfx3d;
    for (k = 0; k < RTL_NUMBER_OF(layouts); ++k)
    {
        PS4_WDDM_3D_CMD base = layouts[k].Gs ? TessGsRecord(PS4_WDDM_3D_CMD_VERSION_TESS_GS, TRUE) :
                                               TessRecord(4, 16, 3, 1, 3), cmd;
        const PS4_3D_TESS_DRAW tess = *Ps4WddmTess(&base);
        PS4_WDDM_3D_ADDRS addrs = {0};
        PS4_WDDM_3D_MRT targets;
        BOOLEAN write, dsv;
        ULONGLONG span;
        ULONG slots = 0;

        memset(Ps4WddmTessMutable(&base), 0, sizeof(tess));
        base.Version = layouts[k].Version;
        *Ps4WddmTessMutable(&base) = tess;
        if (layouts[k].Mrt)
        {
            Ps4WddmMrtMutable(&base)->ExportMask = 0x80;
            Ps4WddmMrtMutable(&base)->Rtvs[6] = (PS4_3D_RTV_BINDING){.Address = 0x13100,
                .Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 129, .Height = 5, .PitchBytes = 768,
                .ColorWriteMask = 6};
        }
        if (layouts[k].DrawAuto)
        {
            CHECK(!Ps4WddmValidTessDraw(&base)); /* The count is not in the record. */
            base.VertexOrIndexCount = 0;
            base.Vbs[0] = (PS4_3D_BUFFER_BINDING){.Address = 0x12100, .ByteSize = 512, .Stride = 16};
            base.DrawAuto = (PS4_3D_DRAW_AUTO_DRAW){.CursorAddress = 0x13100, .OffsetBytes = 256,
                .StrideBytes = 16, .BufferBytes = 768};
        }
        CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&base) && PS4_WDDM_3D_CMD_HAS_TESS(&base));
        CHECK(!!PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(&base) == layouts[k].DrawAuto &&
              !!Ps4WddmValidDrawAuto(&base) == layouts[k].DrawAuto);
        CHECK(!!PS4_WDDM_3D_CMD_HAS_MRT(&base) == layouts[k].Mrt);
        CHECK(!!PS4_WDDM_3D_CMD_HAS_POINT_GS(&base) == layouts[k].Gs && !PS4_WDDM_3D_CMD_HAS_SO(&base));
        CHECK(!!Ps4WddmTessHasGs(&base) == layouts[k].Gs && Ps4WddmValidTessDraw(&base));
        CHECK(!layouts[k].Gs || Ps4WddmValidPointGsDraw(&base));
        /* Volumes with mips need the space that a GS and DrawAuto use. */
        cmd = base;
        CHECK(!PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd));
        Ps4WddmTessMutable(&cmd)->Flags |= PS4_3D_TESS_VOLUME_MIPS;
        CHECK(!!PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&cmd) == (layouts[k].Mrt && !layouts[k].Gs));
        CHECK(!!Ps4WddmValidTessDraw(&cmd) == (layouts[k].Mrt && !layouts[k].Gs));

        for (i = FIELD_OFFSET(PS4_WDDM_3D_CMD, Cs); i < sizeof(base); i += 4)
        {
            const BOOLEAN ring = i == PS4_3D_TESS_RING_PATCH_OFFSET(&base);
            const BOOLEAN code = i == PS4_3D_TESS_HS_PATCH_OFFSET(&base) || i == PS4_3D_TESS_DS_PATCH_OFFSET(&base);
            const BOOLEAN valid = Ps4IsValid3dPatchSlot(&base, i, &write, &dsv);

            CHECK(Ps4TessPatchSpan(&base, i, &span) == (ring || code));
            if (ring || code)
                CHECK(valid && write == ring && !dsv);
            if (layouts[k].Mrt && Ps4MrtPatchTarget(&base, i))
                CHECK(valid && write && !dsv);
            slots += valid;
        }
        CHECK(slots == layouts[k].Slots);

        cmd = base;
        Ps4Zero3dCmdAddresses(&cmd);
        CHECK(!Ps4WddmTess(&cmd)->Hs.CodeAddress && !Ps4WddmTess(&cmd)->Ds.CodeAddress &&
              !Ps4WddmTess(&cmd)->RingAddress && Ps4WddmValidTessDrawShape(&cmd, FALSE));
        CHECK(!layouts[k].Mrt || !Ps4WddmMrt(&cmd)->Rtvs[6].Address);
        CHECK(!layouts[k].Gs || !cmd.PointGs.RingAddress);

        /* A GS needs its own probe; vertex buffers 4..31 need the place of its patches. */
        CHECK(Ps4WddmTranslateTess(FixtureDma, &base, &addrs) == !layouts[k].Gs);
        gfx3d.TessGsProbePassed = TRUE;
        CHECK(Ps4WddmTranslateTess(FixtureDma, &base, &addrs) && addrs.TessHsCode == 0x20200);
        gfx3d.TessGsProbePassed = FALSE;
        cmd = base;
        cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
        CHECK(Ps4WddmValidTessDrawShape(&cmd, FALSE) == !layouts[k].Gs);
        cmd = base;
        cmd.PointGs.OutputFlags = PS4_3D_GS_WRITES_VIEWPORT;
        CHECK(!layouts[k].Gs || !Ps4WddmValidTessDrawShape(&cmd, FALSE));

        if (layouts[k].Mrt)
        {
            CHECK(Ps4WddmTranslateMrt(FixtureDma, &base, &addrs, &targets, NULL));
            CHECK(targets.Rtvs[6].Address == 0x23100 && targets.ExportMask == 0x80);
            Ps4WddmMrtMutable(&base)->Flags = PS4_3D_MRT_VOLUME_MIPS;
            CHECK(!Ps4WddmTranslateMrt(FixtureDma, &base, &addrs, &targets, NULL));
        }
        if (layouts[k].DrawAuto)
        {
            cmd = base;
            Ps4Zero3dCmdAddresses(&cmd);
            CHECK(!cmd.DrawAuto.CursorAddress && cmd.DrawAuto.BufferBytes == 768);
            CHECK(Ps4WddmValidDrawAutoShape(&cmd, FALSE) && !Ps4WddmValidDrawAuto(&cmd));
            cmd = base;
            cmd.VertexOrIndexCount = 4;
            CHECK(!Ps4WddmValidTessDraw(&cmd) && !Ps4WddmValidDrawAuto(&cmd));
            cmd = base;
            cmd.InstanceCount = 2;
            CHECK(!Ps4WddmValidTessDraw(&cmd));
        }
        cmd = base;
        cmd.Size += 64;
        CHECK(layouts[k].Mrt || !Ps4WddmValidExtLayout(&cmd));
    }
    FixtureDma->Gfx3d = old_gfx3d;
}

static void TestStencilSrv(void)
{
    PS4_3D_SRV_BINDING srv = {.Format = PS4_3D_FMT_S8_UINT_IN_Y, .Width = 16, .Height = 18,
        .DepthOrArray = 1, .PitchBytes = 64, .Flags = PS4_3D_SRV_FLAG_DEPTH_1D_TILED,
        .MipLevels = 1, .ByteSize = 1536};
    ULONGLONG span;
    ULONG desc[8];

    CHECK(Ps4Gfx3dStencilSrvSpan(&srv, &span) && span == 1536);
    Ps4WddmBuildSrvDesc(0x21800, &srv, desc);
    CHECK(desc[0] == 0x218 && desc[1] == (4UL << 26 | 1UL << 20));
    CHECK(desc[2] == (17UL << 14 | 15UL));
    CHECK(desc[3] == (9UL << 28 | 5UL << 20 | 4UL << 3)); /* S8 in Y */
    CHECK(desc[4] == (63UL << 13));
    --srv.ByteSize;
    CHECK(!Ps4Gfx3dStencilSrvSpan(&srv, &span));
    ++srv.ByteSize;
    srv.MipLevels = 2;
    CHECK(!Ps4Gfx3dStencilSrvSpan(&srv, &span));
    srv.MipLevels = 1;
    srv.Flags |= PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY);
    CHECK(Ps4Gfx3dStencilSrvSpan(&srv, &span));
    /* The slices of the plane are contiguous. */
    srv.DepthOrArray = 2;
    CHECK(!Ps4Gfx3dStencilSrvSpan(&srv, &span));
    srv.ByteSize *= 2;
    CHECK(Ps4Gfx3dStencilSrvSpan(&srv, &span) && span == 3072);
    Ps4WddmBuildSrvDesc(0x21800, &srv, desc);
    CHECK(desc[4] == (63UL << 13 | 1UL) && desc[5] == 1UL << 13);
    srv.Flags = PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    CHECK(!Ps4Gfx3dStencilSrvSpan(&srv, &span));
}

/* Levels 1 and 2 of 40 x 20 texels in three slices: a pitch of 64, 32 and 16 texels in both planes. */
static void TestDepthMipsSrv(void)
{
    static const struct { ULONG Format, Bytes, Data, Num; } planes[] = {
        {PS4_3D_FMT_D32_FLOAT, 4, 4, 7}, {PS4_3D_FMT_D24_UNORM_S8_UINT, 4, 4, 7}, {PS4_3D_FMT_R32_FLOAT, 4, 4, 7},
        {PS4_3D_FMT_D16_UNORM, 2, 2, 0}, {PS4_3D_FMT_R16_UNORM, 2, 2, 0}, {PS4_3D_FMT_S8_UINT_IN_Y, 1, 1, 4},
    };
    ULONGLONG span;
    ULONG desc[8], i;

    for (i = 0; i < RTL_NUMBER_OF(planes); ++i)
    {
        const ULONG last = planes[i].Bytes == 1 ? 256 : 128 * planes[i].Bytes; /* Stencil slices take 256 bytes. */
        PS4_3D_SRV_BINDING srv = {
            .Format = planes[i].Format, .Width = 40, .Height = 20, .DepthOrArray = 2, .MipLevels = 2,
            .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(1, 3),
            .ByteSize = 4 * (64 * 32 * planes[i].Bytes + 32 * 16 * planes[i].Bytes + last),
            .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_DEPTH_1D_TILED |
                     PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY) | 1u << PS4_3D_SRV_MIP2D_FIRST_SHIFT};

        CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span) && span == srv.ByteSize);
        CHECK(Ps4Gfx3dStencilSrvSpan(&srv, &span) == (planes[i].Bytes == 1));
        Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
        CHECK((desc[1] >> 20 & 63) == planes[i].Data && desc[1] >> 26 == planes[i].Num);
        CHECK((desc[3] >> 12) == (13UL << 16 | 1UL << 13 | (ULONG)PS4_GFX3D_TILE_DEPTH_1D << 8 | 2UL << 4 | 1UL));
        CHECK(desc[4] == (63UL << 13 | 2UL) && desc[5] == (2UL << 13 | 1UL));
        srv.Flags |= 1UL << (PS4_3D_SRV_MIP2D_MINLOD_SHIFT + 8);
        CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
        srv.Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_DEPTH_1D_TILED |
                    PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
        CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    }
}

static void TestNativeMipsSrv(void)
{
    /* Four padded slices of 8x8 blocks on each level, 2048 bytes. */
    const PS4_3D_SRV_BINDING bc1 = {
        .Format = PS4_3D_FMT_BC1_UNORM, .Width = 16, .Height = 16, .DepthOrArray = 2, .MipLevels = 2,
        .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(1, 3), .ByteSize = 6144,
        .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY) |
                 1u << PS4_3D_SRV_MIP2D_FIRST_SHIFT};
    PS4_3D_SRV_BINDING srv = bc1;
    PS4_WDDM_3D_ADDRS addrs = {0};
    PS4_WDDM_3D_CMD cmd = {0};
    ULONG desc[8], dim[4], volume[3 * 8];
    ULONGLONG span;

    CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span) && span == 6144);
    CHECK(Ps4Gfx3dExtSrvSpan(&cmd, &srv, &span) && span == 6144);
    Ps4WddmBuildSrvDesc(0x21800, &srv, desc);
    CHECK(desc[0] == 0x218 && desc[2] == (15UL << 14 | 15UL));
    CHECK((desc[3] >> 12) == (13UL << 16 | 1UL << 13 | 13UL << 8 | 2UL << 4 | 1UL));
    CHECK(desc[4] == (31UL << 13 | 2UL) && desc[5] == (2UL << 13 | 1UL) && desc[6] == 0 && desc[7] == 0);
    Ps4WddmBuildSrvDims(&srv, FALSE, dim);
    CHECK(dim[0] == 8 && dim[1] == 8 && dim[2] == 2 && dim[3] == 2);

    srv.ByteSize--;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.DepthOrArray = 3; /* Past the last slice. */
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.Flags |= PS4_3D_SRV_FLAG_BC_1D;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.Flags |= PS4_3D_SRV_FLAG_BUFFER;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.Format = PS4_3D_FMT_D32_FLOAT;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.MipLevels = 0;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv.MipLevels = MAXULONG;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    srv = bc1;
    srv.Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS; /* A 2D view of an array. */
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));

    /* The second cube of two: 16 padded slices of 16x16 texels, then 16 of 8x8. */
    srv = (PS4_3D_SRV_BINDING){
        .Format = PS4_3D_FMT_R16G16B16A16_FLOAT, .Width = 16, .Height = 16, .DepthOrArray = 6, .MipLevels = 2,
        .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(6, 12), .ByteSize = 16 * (128 * 16 + 64 * 8),
        .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_CUBE)};
    CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
    CHECK((desc[3] >> 12) == (11UL << 16 | 1UL << 13 | 8UL << 8 | 1UL << 4));
    CHECK(desc[4] == (15UL << 13 | 1UL) && desc[5] == (11UL << 13 | 6UL));
    srv.Height = 15;
    CHECK(!Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));

    /* 20 texels of 12 bytes are 60 elements in a row of 64, which is 21 whole texels. */
    srv = (PS4_3D_SRV_BINDING){
        .Format = PS4_3D_FMT_R32G32B32_FLOAT, .Width = 20, .Height = 16, .DepthOrArray = 1, .MipLevels = 2,
        .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(0, 1), .ByteSize = 256 * 16 + 128 * 8,
        .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D)};
    CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span) && span == srv.ByteSize);
    Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
    CHECK(desc[4] == 20UL << 13 && (desc[1] >> 20 & 63) == 13 && (desc[3] >> 20 & 31) == PS4_GFX3D_TILE_LINEAR_ALIGNED);

    /* A BC3 volume of 5 slices, padded to 8, then 2 and 1: all of 8x8 blocks. */
    srv = (PS4_3D_SRV_BINDING){
        .Format = PS4_3D_FMT_BC3_UNORM, .Width = 20, .Height = 12, .DepthOrArray = 5, .MipLevels = 2,
        .PitchBytes = PS4_3D_SRV_NATIVE_SLICES(0, 1), .ByteSize = 1024 * (8 + 2 + 1),
        .Flags = PS4_3D_SRV_FLAG_NATIVE_MIPS | PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D) |
                 1u << PS4_3D_SRV_MIP2D_FIRST_SHIFT};
    CHECK(Ps4Gfx3dVolumeSrvSpan(&srv, &span) && span == srv.ByteSize);
    CHECK(Ps4Gfx3dExtSrvSpan(&cmd, &srv, &span) && span == srv.ByteSize);
    {
        /* A section holds the descriptor that the fixed record would give the volume. */
        static ULONG table[PS4_3D_TESS_TBL_END / sizeof(ULONG)];
        ULONG descOffset, dimOffset, stage;

        Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
        Ps4WddmBuildSrvDims(&srv, FALSE, dim);
        CHECK((desc[3] >> 12) == (10UL << 16 | 1UL << 13 | 13UL << 8 | 2UL << 4 | 1UL));
        for (stage = PS4_3D_EXT_STAGE_VS; stage <= PS4_3D_EXT_STAGE_PS; ++stage)
        {
            const ULONG slot = stage == PS4_3D_EXT_STAGE_VS ? 3 : 16;

            CHECK(Ps4WddmExtSrvOffsets(stage, slot, &descOffset, &dimOffset));
            CHECK(Ps4Gfx3dWriteExtSrv(NULL, &cmd, stage, slot, &srv, 0x100000, FALSE, table));
            CHECK(!memcmp(&table[descOffset / sizeof(ULONG)], desc, sizeof(desc)) &&
                  !memcmp(&table[dimOffset / sizeof(ULONG)], dim, sizeof(dim)));
        }
        CHECK(!Ps4Gfx3dWriteExtSrv(NULL, &cmd, PS4_3D_EXT_STAGE_PS, 16, &srv, 0x100080, FALSE, table));
    }
    CHECK(Ps4WddmVolumeSrvLayout(&srv, 0x100000, volume, &span));
    CHECK(volume[0] == 0x1000 && volume[8] == 0x1000);
    CHECK((volume[3] >> 12) == (10UL << 16 | 1UL << 13 | 13UL << 8 | 1UL << 4 | 1UL));
    CHECK((volume[11] >> 12) == (10UL << 16 | 1UL << 13 | 13UL << 8 | 2UL << 4 | 2UL));
    CHECK(volume[4] == (31UL << 13 | 4UL) && volume[12] == volume[4] && volume[5] == 0);
    CHECK(!Ps4WddmVolumeSrvLayout(&srv, 0x100080, volume, &span));
    Ps4WddmBuildSrvDims(&srv, FALSE, dim);
    CHECK(dim[0] == 10 && dim[1] == 6 && dim[2] == 2 && dim[3] == 2);

    /* A storage view of one level keeps its own pitch and only pads the slices. */
    srv = (PS4_3D_SRV_BINDING){
        .Format = PS4_3D_FMT_R32_UINT, .Width = 16, .Height = 5, .DepthOrArray = 2, .MipLevels = 1,
        .PitchBytes = 256, .Flags = PS4_3D_SRV_FLAG_PADDED_ROWS |
                                    PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY)};
    CHECK(Ps4WddmSrvSpanBytes(&srv) > 256 * 12 && Ps4WddmSrvSpanBytes(&srv) <= 256 * 16);
    Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
    CHECK((desc[3] & 1UL << 25) != 0 && (desc[3] >> 12 & 0xFF) == 0);
    cmd.Op = PS4_3D_OP_CLEAR_UAV;
    cmd.CsUavs[0] = bc1;
    cmd.CsUavs[0].Address = 1;
    CHECK(!Ps4WddmTranslateUavs(FixtureDma, &cmd, &addrs));

    srv = bc1;
    srv.MipLevels = 1;
    srv.ByteSize = 4096;
    srv.Flags |= (ULONG)PS4_3D_SRV_MIP2D_MINLOD_EMPTY << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
    CHECK(Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY);

    /* Views of several levels take any min LOD up to their last level. */
    srv = bc1;
    CHECK(srv.MipLevels > 1);
    srv.Flags |= ((srv.MipLevels - 1) << 8) << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
    CHECK(Ps4WddmValidResourceMinLod(&srv) && Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
    Ps4WddmBuildSrvDesc(0x100000, &srv, desc);
    CHECK(desc[7] == (srv.MipLevels - 1) << 8);
    srv.Flags += 1UL << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
    CHECK(!Ps4WddmValidResourceMinLod(&srv) && !Ps4Gfx3dNativeMipsSrvSpan(&srv, &span));
}

static void TestNativeMip2dSrv(void)
{
    PS4_3D_SRV_BINDING srv = {
        .Format = PS4_3D_FMT_R8G8B8A8_UNORM, .Width = 137, .Height = 9,
        .PitchBytes = 1024, .ByteSize = 20224, .Flags = PS4_3D_SRV_FLAG_NATIVE_MIP2D,
        .DepthOrArray = 1, .MipLevels = 8,
    };
    ULONG desc[8] = {0, 0, 0, 0x81200000};
    ULONG dim[4] = {0, 0, 1, 8};
    ULONGLONG span;

    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 20224);
    Ps4WddmSetNativeMip2d(&srv, desc, dim);
    CHECK(((desc[3] >> 12) & 255) == 0x70 && (desc[3] & (1u << 25)) != 0);
    CHECK(dim[0] == 137 && dim[1] == 9);
    CHECK(((desc[3] >> 20) & 31) == PS4_GFX3D_TILE_LINEAR_ALIGNED && (desc[3] >> 28) == 8);
    srv.ByteSize--;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.ByteSize++;
    srv.PitchBytes = 768;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.PitchBytes = 1024;
    srv.DepthOrArray = 2;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.DepthOrArray = 1;
    srv.Flags |= PS4_3D_SRV_FLAG_BUFFER;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));

    /* 129 -> 64: mip 1 uses a 512-byte pitch, not the 256 bytes of a
     * separately based 64-wide chain. Validate the prefix from resource mip 0. */
    srv.Width = 129;
    srv.Flags = PS4_3D_SRV_FLAG_NATIVE_MIP2D | (1u << PS4_3D_SRV_MIP2D_FIRST_SHIFT);
    srv.MipLevels = dim[3] = 2;
    srv.ByteSize = 18944;
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    Ps4WddmSetNativeMip2d(&srv, desc, dim);
    CHECK(((desc[3] >> 12) & 255) == 0x21);
    CHECK(dim[0] == 64 && dim[1] == 4 && dim[3] == 2);
    CHECK(desc[7] == 0 && Ps4PackResourceMinLod(0.5f, 1, 2) == 0);
    srv.Flags |= Ps4PackResourceMinLod(1.5f, 1, 2);
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    Ps4WddmSetNativeMip2d(&srv, desc, dim);
    CHECK(desc[7] == 128 && ((desc[3] >> 12) & 255) == 0x21 &&
         dim[0] == 64 && dim[1] == 4 && dim[3] == 2);
    srv.Flags &= ~PS4_3D_SRV_MIP2D_MINLOD_MASK;
    CHECK(PS4_3D_SRV_MIP2D_MINLOD(Ps4PackResourceMinLod(2.0f, 1, 2)) == 256);
    srv.Flags |= 257u << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.Flags &= ~PS4_3D_SRV_MIP2D_MINLOD_MASK;
    srv.Flags |= Ps4PackResourceMinLod(2.001f, 1, 2);
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY);
    srv.Flags |= 1u << PS4_3D_SRV_MIP2D_MINLOD_SHIFT;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.Flags &= ~PS4_3D_SRV_MIP2D_MINLOD_MASK;
    srv.Format = PS4_3D_FMT_B8G8R8A8_SRGB;
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    srv.Format = PS4_3D_FMT_R8G8B8A8_SRGB;
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    srv.Format = PS4_3D_FMT_B8G8R8X8_SRGB;
    CHECK(Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span) && span == 18944);
    srv.Format = PS4_3D_FMT_BC7_SRGB;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.Format = PS4_3D_FMT_R8G8B8A8_UNORM;
    srv.ByteSize = 2560; /* Span relative to mip 1, not resource mip 0. */
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.MipLevels = MAXULONG;
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));
    srv.MipLevels = 2;
    srv.Flags |= (15u << PS4_3D_SRV_MIP2D_FIRST_SHIFT);
    CHECK(!Ps4Gfx3dNativeMip2dSrvSpan(&srv, &span));

    srv.MipLevels = 1;
    srv.Flags = Ps4PackResourceMinLod(0.5f, 0, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY && (desc[3] & 0xff000u) == 0);
    srv.Flags |= PS4_3D_SRV_FLAG_BUFFER;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));

    {
        PS4_3D_SRV_BINDING bc = {
            .Format = PS4_3D_FMT_BC4_UNORM, .Width = 8, .Height = 8,
            .PitchBytes = 16, .ByteSize = 32, .DepthOrArray = 1, .MipLevels = 1,
            .Flags = Ps4PackResourceMinLod(0.5f, 0, 1),
        };
        CHECK(Ps4WddmValidResourceMinLod(&bc));
        Ps4WddmBuildSrvDesc(0x100000ULL, &bc, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
              ((desc[3] >> 9) & 7) == CIK_SQ_SEL_1 &&
              (desc[3] >> 28) == CIK_SQ_RSRC_IMG_2D &&
              ((desc[4] >> 13) & 0x3fff) == 7);
        bc.Flags |= PS4_3D_SRV_FLAG_BC_1D;
        CHECK(!Ps4WddmValidResourceMinLod(&bc));
        bc.Flags = Ps4PackResourceMinLod(0.5f, 0, 1) | PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY);
        bc.DepthOrArray = 2;
        bc.ByteSize *= 2;
        CHECK(Ps4WddmValidResourceMinLod(&bc));
        Ps4WddmBuildSrvDesc(0x100000ULL, &bc, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
              (desc[3] >> 28) == CIK_SQ_RSRC_IMG_2D_ARRAY && (desc[4] & 0x1fff) == 1);
        bc.MipLevels = 2;
        CHECK(!Ps4WddmValidResourceMinLod(&bc));
    }

    {
        PS4_3D_SRV_BINDING integer = {
            .Format = PS4_3D_FMT_R32_UINT, .Width = 8, .Height = 8,
            .PitchBytes = 32, .ByteSize = 256, .DepthOrArray = 1, .MipLevels = 1,
            .Flags = Ps4PackResourceMinLod(0.5f, 0, 1),
        };
        CHECK(Ps4WddmValidResourceMinLod(&integer));
        Ps4WddmBuildSrvDesc(0x100000ULL, &integer, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
              ((desc[1] >> 26) & 0xf) == CIK_IMG_NUM_FORMAT_UINT &&
              ((desc[3] >> 9) & 7) == CIK_SQ_SEL_1);
        integer.Format = PS4_3D_FMT_R8G8B8A8_SINT;
        CHECK(Ps4WddmValidResourceMinLod(&integer));
        Ps4WddmBuildSrvDesc(0x100000ULL, &integer, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
              ((desc[1] >> 26) & 0xf) == CIK_IMG_NUM_FORMAT_SINT &&
              ((desc[3] >> 9) & 7) == CIK_SQ_SEL_W);
        integer.Format = PS4_3D_FMT_R32G32B32_UINT;
        CHECK(!Ps4WddmValidResourceMinLod(&integer));
    }

    {
        PS4_3D_SRV_BINDING single = {
            .Format = PS4_3D_FMT_R8_UNORM, .Width = 8, .Height = 8,
            .PitchBytes = 64, .ByteSize = 512, .DepthOrArray = 1, .MipLevels = 1,
            .Flags = Ps4PackResourceMinLod(0.5f, 0, 1),
        };
        CHECK(Ps4WddmValidResourceMinLod(&single));
        Ps4WddmBuildSrvDesc(0x100000ULL, &single, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY && ((desc[3] >> 20) & 31) == PS4_GFX3D_TILE_LINEAR_ALIGNED);
        single.Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
        CHECK(!Ps4WddmValidResourceMinLod(&single));
        single.Format = PS4_3D_FMT_R16_UNORM;
        single.PitchBytes = 128;
        single.ByteSize = 1024;
        CHECK(Ps4WddmValidResourceMinLod(&single));
        Ps4WddmBuildSrvDesc(0x100000ULL, &single, desc);
        CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY && ((desc[3] >> 20) & 31) == PS4_GFX3D_TILE_DEPTH_1D);
        single.MipLevels = 2;
        CHECK(!Ps4WddmValidResourceMinLod(&single));
    }

    srv.Format = PS4_3D_FMT_R32_FLOAT;
    srv.Flags = Ps4PackResourceMinLod(0.5f, 0, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY);
    srv.Flags |= PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          ((desc[3] >> 20) & 31) == PS4_GFX3D_TILE_DEPTH_1D);
    srv.Flags |= PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY);
    srv.DepthOrArray = 2;
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          (desc[3] >> 28) == CIK_SQ_RSRC_IMG_2D_ARRAY &&
          ((desc[3] >> 20) & 31) == PS4_GFX3D_TILE_DEPTH_1D && (desc[4] & 0x1fff) == 1);
    srv.Flags &= ~PS4_3D_SRV_FLAG_DEPTH_1D_TILED;
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    srv.Flags |= PS4_3D_SRV_FLAG_BUFFER;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));
    srv.Format = PS4_3D_FMT_R8G8B8A8_UNORM;

    srv.Height = 1;
    srv.DepthOrArray = 2;
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_1D_ARRAY) |
                Ps4PackResourceMinLod(2.25f, 2, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          (desc[3] >> 28) == CIK_SQ_RSRC_IMG_1D_ARRAY);
    srv.Height = 2;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));

    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY) |
                Ps4PackResourceMinLod(2.25f, 2, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          (desc[3] >> 28) == CIK_SQ_RSRC_IMG_2D_ARRAY);
    srv.MipLevels = 2;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));

    srv.MipLevels = 1;
    srv.Width = srv.Height;
    srv.DepthOrArray = 12;
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_CUBE) |
                Ps4PackResourceMinLod(2.25f, 2, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    Ps4WddmBuildSrvDesc(0x100000ULL, &srv, desc);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          (desc[3] >> 28) == CIK_SQ_RSRC_IMG_CUBE && (desc[4] & 0x1fffu) == 1);
    srv.DepthOrArray = 7;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));

    srv.DepthOrArray = 2;
    srv.PitchBytes = 256;
    srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D) |
                Ps4PackResourceMinLod(1.25f, 1, 1);
    CHECK(Ps4WddmValidResourceMinLod(&srv));
    CHECK(Ps4WddmVolumeSrvLayout(&srv, 0x100000ULL, desc, &span) && span == 1024);
    CHECK(desc[7] == PS4_3D_SRV_MIP2D_MINLOD_EMPTY &&
          (desc[3] >> 28) == CIK_SQ_RSRC_IMG_3D && (desc[4] & 0x1fffu) == 1);
    srv.MipLevels = 2;
    CHECK(!Ps4WddmValidResourceMinLod(&srv));
}

static void TestBgrxSrgbSrv(void)
{
    PS4_WDDM_IMG_FMT format;
    PS4_WDDM_CB_FMT color;

    CHECK(Ps4Gfx3dFormatBytesPerPixel(PS4_3D_FMT_B8G8R8X8_SRGB) == 4);
    CHECK(Ps4WddmMapImgFormat(PS4_3D_FMT_B8G8R8X8_SRGB, &format));
    CHECK(format.DataFormat == 10 && format.NumFormat == 9 && format.Bpp == 4);
    CHECK(format.SelX == 6 && format.SelY == 5 && format.SelZ == 4 && format.SelW == 1);
    CHECK(!Ps4WddmMapCbFormat(PS4_3D_FMT_B8G8R8X8_SRGB, &color));
}

static void TestRgb32BufferSrv(void)
{
    const ULONG formats[] = {PS4_3D_FMT_R32G32B32_FLOAT, PS4_3D_FMT_R32G32B32_UINT,
                             PS4_3D_FMT_R32G32B32_SINT};
    const ULONG number_formats[] = {7, 4, 5};
    const ULONGLONG base = 0x230000100cULL;
    ULONG desc[8];
    PS4_WDDM_IMG_FMT image;

    for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i)
    {
        PS4_3D_SRV_BINDING srv = {
            .Format = formats[i], .Width = 2, .Height = 1, .PitchBytes = 12,
            .ByteSize = 24, .Flags = PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER,
        };
        Ps4WddmBuildSrvDesc(base, &srv, desc);
        CHECK(desc[0] == 0x100c && desc[1] == ((12u << 16) | 0x23));
        CHECK(desc[2] == 2 && desc[3] == (0x683acu | (number_formats[i] << 12)));
        srv.ByteSize = 23;
        Ps4WddmBuildSrvDesc(base, &srv, desc);
        CHECK(desc[2] == 1);
        CHECK(Ps4WddmMapImgFormat(formats[i], &image) && image.Bpp == 12);
    }
}

/* Images that need the GfxTextureFormats gate: 12-byte texels, and pairs of texels in 4 bytes. */
static void TestExtraImageSrvs(void)
{
    static const struct { ULONG Format, Data, Number, Bytes; } rows[] = {
        {PS4_3D_FMT_R32G32B32_FLOAT, 13, 7, 12}, {PS4_3D_FMT_R32G32B32_UINT, 13, 4, 12},
        {PS4_3D_FMT_R32G32B32_SINT, 13, 5, 12}, {PS4_3D_FMT_R8G8_B8G8_UNORM, 32, 0, 2},
        {PS4_3D_FMT_G8R8_G8B8_UNORM, 33, 0, 2}};
    const PS4_WDDM_3D_CMD cmd = {.Op = PS4_3D_OP_DRAW};
    PS4_WDDM_3D_CMD blit = {.Op = PS4_3D_OP_BLT_CONVERT, .SrcWidth = 16, .SrcHeight = 16};
    ULONG desc[8];
    ULONGLONG span;

    for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i)
    {
        PS4_3D_SRV_BINDING srv = {.Format = rows[i].Format, .Width = 100, .Height = 3, .DepthOrArray = 2,
                                  .MipLevels = 1, .PitchBytes = 128 * rows[i].Bytes,
                                  .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D_ARRAY)};
        PS4_WDDM_CB_FMT color;

        Ps4WddmBuildSrvDesc(0x120000, &srv, desc);
        CHECK(desc[0] == 0x1200 && desc[1] == (rows[i].Data << 20 | rows[i].Number << 26));
        CHECK(desc[2] == (99UL | 2UL << 14) && desc[3] == (13UL << 28 | 8UL << 20 | 0x3acUL));
        CHECK(desc[4] == (127UL << 13 | 1UL) && desc[5] == 1UL << 13);
        CHECK(Ps4WddmSrvSpanBytes(&srv) == (128 * 5 + 100) * rows[i].Bytes);
        CHECK(Ps4Gfx3dExtSrvSpan(&cmd, &srv, &span) && span >= Ps4WddmSrvSpanBytes(&srv));
        srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D);
        CHECK(Ps4Gfx3dVolumeSrvSpan(&srv, &span) && span == 128 * 6 * rows[i].Bytes);
        CHECK(!Ps4WddmMapCbFormat(rows[i].Format, &color));
        CHECK(!Ps4WddmValidBltExtent(&blit, rows[i].Format, 0x1000, 16, 16));
    }
    CHECK(Ps4WddmValidBltExtent(&blit, PS4_3D_FMT_R8G8B8A8_UNORM, 0x1000, 16, 16));
}

static void TestLocalResourceTranslation(void)
{
    ULONG vram[4];
    SOFTGPU_DEVICE device = {.LocalMemory = (PUCHAR)vram};
    PS4_GMC7_STATE gmc = {
        .WddmVramReserve = {.CpuPhys = 0x13f000000ULL, .GpuMcAddr = 0xf3f000000ULL,
                            .Size = sizeof(vram)},
    };
    PS4_WDDM_DMA_STATE dma = {
        .Enabled = TRUE, .Device = &device, .Gmc = &gmc,
        .SlabPhysBase = 0x20000000, .SlabSize = sizeof(vram),
        .SlabGart = {.GpuMcAddr = 0xf40000000ULL},
    };
    ULONGLONG slab_mc, vram_mc;

    CHECK(Ps4WddmTranslateResourceAddr(&dma, dma.SlabPhysBase + 4, 12, &slab_mc));
    CHECK(Ps4WddmTranslateResourceAddr(&dma, gmc.WddmVramReserve.CpuPhys + 4, 12, &vram_mc));
    CHECK(slab_mc == 0xf40000004ULL && vram_mc == 0xf3f000004ULL);
    CHECK(!Ps4WddmTranslateResourceAddr(&dma, gmc.WddmVramReserve.CpuPhys + 4, 13, &vram_mc));
    device.LocalMemory = NULL;
    CHECK(!Ps4WddmTranslateResourceAddr(&dma, gmc.WddmVramReserve.CpuPhys + 4, 12, &vram_mc));
    CHECK(Ps4WddmTranslateResourceAddr(&dma, dma.SlabPhysBase + 4, 12, &slab_mc));
}

static void TestLocalMemoryPaging(void)
{
    ULONG slab[] = {1, 2, 3, 4};
    ULONG vram[] = {5, 6, 7, 8};
    ULONG backing[] = {9, 10};
    const ULONGLONG slab_base = 0x20000000;
    const ULONGLONG vram_base = 0x13f000000;
    SOFTGPU_DEVICE device = {
        .FrameBuffer = (PUCHAR)slab, .FrameBufferPhys = {slab_base},
        .FrameBufferSize = sizeof(slab),
        .LocalMemory = (PUCHAR)vram, .LocalMemoryPhysical = {vram_base},
        .LocalMemorySize = sizeof(vram), .DmaWorkspaceSize = 4096,
    };
    SOFTGPU_CMD cmd = {
        .SlabAddress = vram_base + sizeof(ULONG),
        .SystemAddress = (ULONG_PTR)backing, .ByteCount = sizeof(backing),
        .Flags = SOFTGPU_CMD_FLAG_TO_SLAB,
    };

    CHECK(SoftGpuExecutePage(&device, &cmd) == STATUS_SUCCESS);
    CHECK(vram[0] == 5 && vram[1] == 9 && vram[2] == 10 && vram[3] == 8);
    CHECK(slab[1] == 2 && slab[2] == 3);
    cmd.Flags = 0;
    memset(backing, 0, sizeof(backing));
    CHECK(SoftGpuExecutePage(&device, &cmd) == STATUS_SUCCESS);
    CHECK(backing[0] == 9 && backing[1] == 10);
    CHECK(SoftGpuExecuteFillLinear(&device, &cmd) == STATUS_SUCCESS);
    CHECK(vram[0] == 5 && vram[1] == 0 && vram[2] == 0 && vram[3] == 8);

    cmd.SlabAddress = vram_base + sizeof(vram) - sizeof(ULONG);
    CHECK(SoftGpuExecutePage(&device, &cmd) == STATUS_INVALID_ADDRESS);
    CHECK(SoftGpuExecuteFillLinear(&device, &cmd) == STATUS_INVALID_ADDRESS);
    cmd.SlabAddress = vram_base + 1;
    CHECK(SoftGpuExecuteFillLinear(&device, &cmd) == STATUS_INVALID_BUFFER_SIZE);
    CHECK(vram[3] == 8 && backing[0] == 9 && backing[1] == 10);
    device.LocalMemory = NULL;
    CHECK(SoftGpuExecutePage(&device, &cmd) == STATUS_INVALID_ADDRESS);
}

static void TestVidMmSdmaLateRetirement(void)
{
    ULONG vram = 0x10203040, staging = 0, backing = 0;
    BOOLEAN pending;
    HW_RING sdma = {0};
    SOFTGPU_DEVICE device = {.LocalMemory = (PUCHAR)&vram, .LocalMemorySize = sizeof(vram),
                             .LocalMemoryPhysical.QuadPart = 0x13f000000ULL};
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                          .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    PS4_WDDM_DMA_STATE dma = {.Enabled = TRUE, .Device = &device, .Gmc = &gmc, .Sdma = &sdma,
                              .VidMmTransferQualified = TRUE,
                              .VidMmTransferBacking = &staging, .VidMmTransferSize = sizeof(staging),
                              .VidMmTransferMc = 0xf40000000ULL};
    ULONG segment = SoftGpuLocalMemorySegmentId(&device);

    TransferProbe = &dma;
    TransferFence = 6;
    sdma.VidMmDone = 6;
    sdma.Done = 7;
    dma.Resetting = TRUE;
    backing = 0xABCDEF01;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), TRUE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 6 && staging == 0 && vram == 0x10203040);
    dma.Resetting = FALSE;
    backing = 0;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_IO_TIMEOUT);
    CHECK(pending && TransferFence == 7 && backing == 0 && staging == vram);
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma));
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 7 && backing == 0);
    sdma.VidMmDone = 7;
    CHECK(Ps4WddmDmaRetireVidMmTransfer(&dma) && backing == 0);
    vram = 0x50607080;
    sdma.VidMmDone = 8;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_SUCCESS);
    CHECK(!pending && TransferFence == 8 && backing == vram);

    /* Losing confirmation of a GART invalidate must block new copies,
     * but the earlier DMA still needs an independent fence check. */
    backing = 0;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_IO_TIMEOUT);
    CHECK(pending && TransferFence == 9 && backing == 0);
    gmc.GartMdlInvalidationFailed = TRUE;
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma));
    sdma.VidMmDone = 10;
    CHECK(Ps4WddmDmaRetireVidMmTransfer(&dma) && backing == 0);
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 9 && backing == 0);

    gmc.GartMdlInvalidationFailed = FALSE;
    dma.VidMmTransferMc = 0;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, &backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 9 && backing == 0);
    TransferProbe = NULL;
}

static void TestVidMmSdmaQualification(void)
{
    ULONG vram[4 * PAGE_SIZE / sizeof(ULONG)], staging[2 * PAGE_SIZE / sizeof(ULONG)];
    ULONG scratch[PAGE_SIZE / sizeof(ULONG)];
    HW_RING sdma = {0};
    SOFTGPU_DEVICE device = {.LocalMemory = (PUCHAR)vram, .LocalMemorySize = sizeof(vram),
                             .LocalMemoryPhysical.QuadPart = 0x13f000000ULL};
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                          .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    PS4_WDDM_DMA_STATE dma = {.Enabled = TRUE, .Device = &device, .Gmc = &gmc, .Sdma = &sdma,
                              .VidMmTransferBacking = staging, .VidMmTransferSize = sizeof(staging),
                              .VidMmTransferMc = 0xf40000000ULL};

    TransferProbe = &dma;
    TransferFence = 0;
    TransferCorruptFence = 1;
    sdma.VidMmDone = 2;
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, scratch, FALSE) == STATUS_DATA_ERROR);
    CHECK(!dma.VidMmTransferQualified && TransferFence == 1 && !dma.VidMmTransferUnretiredFence);

    TransferCorruptFence = 3;
    sdma.VidMmDone = 3;
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, scratch, FALSE) == STATUS_DATA_ERROR);
    CHECK(!dma.VidMmTransferQualified && TransferFence == 3 && !dma.VidMmTransferUnretiredFence);

    TransferCorruptFence = 7;
    sdma.VidMmDone = 7;
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, scratch, FALSE) == STATUS_DATA_ERROR);
    CHECK(!dma.VidMmTransferQualified && TransferFence == 7 && !dma.VidMmTransferUnretiredFence);

    TransferCorruptFence = 0;
    vram[PAGE_SIZE / sizeof(ULONG)] = 0x55667788;
    sdma.VidMmDone = 11;
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, scratch, FALSE) == STATUS_SUCCESS);
    CHECK(!dma.VidMmTransferQualified && TransferFence == 11 && dma.VidMmTransferCompletedDirections == 0);
    CHECK(vram[0] == 0 && vram[RTL_NUMBER_OF(vram) - 1] == 0);
    CHECK(vram[PAGE_SIZE / sizeof(ULONG)] == 0x55667788);
    BOOLEAN pending;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, SoftGpuLocalMemorySegmentId(&device), 0, vram,
                                     sizeof(staging) + PAGE_SIZE, FALSE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED && !pending && TransferFence == 11);

    sdma.VidMmDone = 14;
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, scratch, FALSE) == STATUS_IO_TIMEOUT);
    CHECK(!dma.VidMmTransferQualified && dma.VidMmTransferUnretiredFence == 15 && scratch[0] == 0);
    TransferProbe = NULL;
}

static void TestVidMmDirectWcProbe(ULONG size)
{
    static ULONG staging[(PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES + PAGE_SIZE) / sizeof(ULONG)];
    const ULONG firstWitness = size / sizeof(ULONG);
    const struct
    {
        NTSTATUS Map, Submit, Unmap, Expected;
        ULONG Completed, Fence, UnmapAttempts;
        BOOLEAN Corrupt, Retain, DrainBusy, CorruptRemap, CorruptFlush;
    } cases[] = {
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, 1, 1, 1, FALSE, FALSE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_DATA_ERROR, 0, 0, 0, FALSE, FALSE, FALSE, FALSE, TRUE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_DATA_ERROR, 0, 0, 0, FALSE, FALSE, FALSE, TRUE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_DATA_ERROR, 3, 3, 1, TRUE, FALSE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 1, 2, 0, TRUE, TRUE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 2, 3, 0, TRUE, TRUE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_DEVICE_BUSY, STATUS_SUCCESS, STATUS_DEVICE_BUSY, 0, 0, 1, FALSE, FALSE, FALSE, FALSE, FALSE},
        {STATUS_IO_TIMEOUT, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 0, 0, 0, FALSE, TRUE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 0, 1, 0, FALSE, TRUE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, STATUS_IO_TIMEOUT, 1, 1, 1, FALSE, TRUE, FALSE, FALSE, FALSE},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 1, 1, 0, FALSE, TRUE, TRUE, FALSE, FALSE},
    };

    for (unsigned i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        PS4_GMC7_STATE gmc = {.GartReady = TRUE};
        Reset(0);
        CHECK(!DirectSource && !DirectGartOwned);
        FixtureDma->Device = &Device;
        FixtureDma->Gmc = &gmc;
        FixtureDma->VidMmTransferBacking = staging;
        FixtureDma->VidMmTransferSize = size + PAGE_SIZE;
        FixtureDma->VidMmTransferMc = 0xf40000000ULL;
        TransferProbe = FixtureDma;
        TransferFence = DirectUnmapAttempts = 0;
        DirectCpuMaps = DirectSourceFlushes = 0;
        TransferCorruptFence = cases[i].Corrupt ? 1 : 0;
        Sdma.VidMmDone = cases[i].Completed;
        DirectMapStatus = cases[i].Map;
        DirectMapFailureRetains = TRUE;
        DirectSubmitStatus = cases[i].Submit;
        DirectUnmapStatus = cases[i].Unmap;
        DirectWaitLeavesBusy = cases[i].DrainBusy;
        DirectCorruptRemap = cases[i].CorruptRemap;
        DirectCorruptFlush = cases[i].CorruptFlush;

        CHECK(Ps4WddmDmaProbeDirectWc(FixtureDma, size) == cases[i].Expected);
        CHECK(TransferFence == cases[i].Fence && DirectUnmapAttempts == cases[i].UnmapAttempts);
        CHECK(DirectSourceFlushes == 2 && DirectCpuMaps == (cases[i].CorruptFlush ? 1 : 2));
        CHECK(FixtureDma->VidMmTransferUnretiredFence ==
              (cases[i].Completed < cases[i].Fence ? cases[i].Fence : 0));
        CHECK(DirectGartOwned == cases[i].Retain && !!DirectSource == cases[i].Retain);
        CHECK(FixtureDma->VidMmDirectProbeMdl == DirectSource && !FixtureDma->VidMmTransferQualified);
        CHECK(gmc.AllocLock == 0 && FixtureDma->VidMmTransferLock == 0);
        if (cases[i].Corrupt && cases[i].Completed == 3)
        {
            CHECK(staging[firstWitness - 1] == 0x4A33B91CUL);
            CHECK(staging[firstWitness + 1] == ((firstWitness - 1) ^ 0x96FE428BUL));
        }
        if (DirectSource)
        {
            /* Simulate the checked engine stop followed by final GART shutdown. */
            DrainSdmaStatus = STATUS_SUCCESS;
            gmc.GartReady = FALSE;
            DirectGartOwned = FALSE;
            Ps4WddmDmaReleaseVidMmTransfer(FixtureDma);
            CHECK(!DirectSource && !FixtureDma->VidMmDirectProbeMdl && !FixtureDma->VidMmTransferBacking);
        }
    }
    DirectWaitLeavesBusy = FALSE;
    TransferProbe = NULL;
}

static void TestVidMmDirectWcUpload(ULONG size)
{
    static ULONG source[PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES / sizeof(ULONG) + 1];
    static ULONG slab[RTL_NUMBER_OF(source) + 2];
    const ULONG end = size / sizeof(ULONG) + 1;
    TEST_MDL mdl = {source, sizeof(source), TRUE};
    enum { NoRecovery, LateFence, IsolatedCancel };
    const struct
    {
        NTSTATUS Map, Submit, Unmap, Expected;
        BOOLEAN Complete, RetainOnMapFailure, Pending;
        unsigned Recovery;
    } cases[] = {
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, TRUE, FALSE, FALSE, NoRecovery},
        {STATUS_DEVICE_BUSY, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_NOT_SUPPORTED, FALSE, FALSE, FALSE, NoRecovery},
        {STATUS_SUCCESS, STATUS_DEVICE_BUSY, STATUS_SUCCESS, STATUS_NOT_SUPPORTED, FALSE, FALSE, FALSE, NoRecovery},
        {STATUS_IO_TIMEOUT, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, FALSE, TRUE, TRUE, NoRecovery},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, FALSE, FALSE, TRUE, LateFence},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, FALSE, FALSE, TRUE, IsolatedCancel},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, STATUS_IO_TIMEOUT, TRUE, FALSE, TRUE, NoRecovery},
    };

    for (ULONG word = 0; word < RTL_NUMBER_OF(source); ++word)
        source[word] = word ^ 0x96FE428BUL;

    for (unsigned i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        PS4_GMC7_STATE gmc = {.Initialized = TRUE, .GartReady = TRUE};
        BOOLEAN pending;
        Reset(0);
        CHECK(!DirectSource && !DirectGartOwned);
        Device.FrameBuffer = (PUCHAR)slab;
        FixtureDma->Device = &Device;
        FixtureDma->Gmc = &gmc;
        FixtureDma->SlabPhysBase = 0x140000000ULL;
        FixtureDma->SlabSize = sizeof(slab);
        FixtureDma->SlabGart = (PS4_GPU_ALLOC){.GpuMcAddr = 0xf44000000ULL, .Size = sizeof(slab)};
        FixtureDma->VidMmTransferQualified = TRUE;
        TransferProbe = FixtureDma;
        DirectSource = &mdl;
        TransferFence = DirectUnmapAttempts = 0;
        TransferCorruptFence = 0;
        DirectMapStatus = cases[i].Map;
        DirectMapFailureRetains = cases[i].RetainOnMapFailure;
        DirectSubmitStatus = cases[i].Submit;
        DirectUnmapStatus = cases[i].Unmap;
        Sdma.VidMmDone = cases[i].Complete ? 1 : 0;
        memset(slab, 0, sizeof(slab));
        slab[0] = slab[end] = 0x11223344;

        mdl.Size = size + sizeof(ULONG);
        CHECK(Ps4WddmDmaUploadVidMmMdl(FixtureDma, SOFTGPU_SEGMENT_ID, sizeof(ULONG), &mdl,
                                      size, &pending) == STATUS_NOT_SUPPORTED);
        FixtureDma->VidMmDirectUploadLimit = size;
        CHECK(Ps4WddmDmaUploadVidMmMdl(FixtureDma, SOFTGPU_SEGMENT_ID, sizeof(ULONG), &mdl,
                                      size + sizeof(ULONG), &pending) == STATUS_NOT_SUPPORTED);
        CHECK(!pending && !DirectGartOwned && TransferFence == 0);
        mdl.Size = size;
        CHECK(Ps4WddmDmaUploadVidMmMdl(FixtureDma, SOFTGPU_SEGMENT_ID, sizeof(ULONG), &mdl,
                                      size, &pending) == cases[i].Expected);
        CHECK(pending == cases[i].Pending && pending == DirectGartOwned);
        CHECK(slab[0] == 0x11223344 && slab[end] == 0x11223344);
        if (TransferFence != 0)
            CHECK(memcmp(slab + 1, source, size) == 0);
        else
            CHECK(slab[1] == 0);

        if (pending)
        {
            const unsigned attempts = DirectUnmapAttempts;
            FixtureDma->Initialized = TRUE;
            CHECK(FixtureDma->VidMmDirectMapUncertain == cases[i].RetainOnMapFailure);
            CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
            CHECK(!Ps4WddmDmaRetireVidMmTransfer(FixtureDma) && DirectGartOwned);
            if (cases[i].Map != STATUS_SUCCESS || !cases[i].Complete)
                CHECK(DirectUnmapAttempts == attempts);
            if (cases[i].Recovery != NoRecovery)
            {
                if (cases[i].Recovery == LateFence)
                    Sdma.VidMmDone = TransferFence;
                else
                {
                    DrainSdmaStatus = STATUS_DEVICE_BUSY;
                    SdmaRecoveryStatus = STATUS_SUCCESS;
                    Sdma.Done = 6;
                }
                CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_SUCCESS);
                CHECK(DirectGartOwned && DirectUnmapAttempts == attempts);
                CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
                CHECK(Ps4WddmDmaRetireVidMmTransfer(FixtureDma) && !DirectGartOwned);
                CHECK(!FixtureDma->VidMmTransferUnretiredFence && !FixtureDma->VidMmDirectSource.Size);
                CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);
                CHECK(SdmaRecoveryAttempts == (cases[i].Recovery == IsolatedCancel));
            }
            else
                CHECK(Ps4WddmDmaQuiesceForWarmRestart(FixtureDma, &Gfx, &Sdma) == STATUS_DEVICE_BUSY);
        }
        DirectGartOwned = FALSE;
        DirectSource = NULL;
    }
    TransferProbe = NULL;
}

static void TestVidMmSdmaAdmissionRequiresDrain(void)
{
    for (unsigned mode = 0; mode < 8; ++mode)
    {
        const PS4_SDMA_VIDMM_PROBE probe = mode == 3 ? Ps4SdmaVidMmBeforeFetch :
                                         mode == 5 ? Ps4SdmaVidMmAfterPrefix : Ps4SdmaVidMmNoProbe;
        const ULONG limit = mode == 7 ? PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES :
                            mode == 6 ? PS4_WDDM_VIDMM_PROBE_BYTES : 0;
        const BOOLEAN downloadOnly = mode == 4 || limit != 0;
        const BOOLEAN qualifyRam = mode == 2 || downloadOnly;
        Reset(0);
        DrainSdmaStatus = STATUS_DEVICE_BUSY;
        CHECK(Ps4WddmDmaEnableVidMmTransfer(FixtureDma, mode == 1, qualifyRam, probe,
                                            downloadOnly, limit) == STATUS_IO_TIMEOUT);
        CHECK(!FixtureDma->VidMmTransferQualified && !FixtureDma->VidMmLateFenceProbeArmed &&
              !FixtureDma->VidMmRamTransferEnabled && !FixtureDma->VidMmPendingFenceProbeArmed &&
              !FixtureDma->VidMmRamDownloadOnly && FixtureDma->VidMmDirectUploadLimit == 0);

        DrainSdmaStatus = STATUS_SUCCESS;
        CHECK(Ps4WddmDmaEnableVidMmTransfer(FixtureDma, mode == 1, qualifyRam, probe,
                                            downloadOnly, limit) == STATUS_SUCCESS);
        CHECK(FixtureDma->VidMmTransferQualified && FixtureDma->VidMmLateFenceProbeArmed == (mode == 1) &&
              FixtureDma->VidMmRamTransferEnabled == qualifyRam &&
              FixtureDma->VidMmRamDownloadOnly == downloadOnly &&
              FixtureDma->VidMmDirectUploadLimit == limit &&
              FixtureDma->VidMmPendingFenceProbeArmed == probe);
    }
}

static void TestVidMmSdmaStartupRetry(void)
{
    ULONG vram[PAGE_SIZE / sizeof(ULONG)], staging[2 * PAGE_SIZE / sizeof(ULONG)], scratch[PAGE_SIZE / sizeof(ULONG)];
    SOFTGPU_DEVICE device = {.LocalMemory = (PUCHAR)vram, .LocalMemorySize = sizeof(vram),
                             .LocalMemoryPhysical.QuadPart = 0x13f000000ULL};
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                          .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    const struct
    {
        NTSTATUS GfxDrain, Recover, SdmaDrain, Expected;
        ULONGLONG DoneAfterRecovery, Submitted, Unretired;
        unsigned Attempts;
    } cases[] = {
        {STATUS_DEVICE_BUSY, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 5, 1, 1, 0},
        {STATUS_SUCCESS, STATUS_DEVICE_BUSY, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 0, 1, 1, 1},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_DEVICE_BUSY, STATUS_IO_TIMEOUT, 5, 1, 1, 1},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_IO_TIMEOUT, 0, 2, 2, 1},
        {STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, STATUS_SUCCESS, 5, 5, 0, 1},
    };

    for (unsigned i = 0; i < RTL_NUMBER_OF(cases); ++i)
    {
        Reset(0);
        FixtureDma->Device = &device;
        FixtureDma->Gmc = &gmc;
        FixtureDma->VidMmTransferBacking = staging;
        FixtureDma->VidMmTransferSize = sizeof(staging);
        FixtureDma->VidMmTransferMc = 0xf40000000ULL;
        TransferProbe = FixtureDma;
        TransferFence = 0;
        DrainGfxStatus = cases[i].GfxDrain;
        SdmaRecoveryStatus = cases[i].Recover;
        DrainSdmaStatus = cases[i].SdmaDrain;
        VidMmDoneAfterStartupRecovery = cases[i].DoneAfterRecovery;
        CHECK(Ps4WddmDmaRunVidMmQualification(FixtureDma, scratch, TRUE) == cases[i].Expected);
        CHECK(SdmaRecoveryAttempts == cases[i].Attempts && TransferFence == cases[i].Submitted);
        CHECK(FixtureDma->VidMmTransferUnretiredFence == cases[i].Unretired);
        CHECK(!FixtureDma->VidMmTransferQualified && !FixtureDma->VidMmRamTransferEnabled);
    }
    TransferProbe = NULL;
}

static void TestVidMmSdmaLateFenceProbe(void)
{
    static unsigned char vram[3 * 1024 * 1024], staging[sizeof(vram)], backing[sizeof(vram)];
    HW_RING sdma = {.VidMmDone = 1};
    SOFTGPU_DEVICE device = {.LocalMemory = vram, .LocalMemorySize = sizeof(vram),
                             .LocalMemoryPhysical.QuadPart = 0x13f000000ULL};
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                          .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    PS4_WDDM_DMA_STATE dma = {.Enabled = TRUE, .Device = &device, .Gmc = &gmc, .Sdma = &sdma,
                              .VidMmTransferQualified = TRUE, .VidMmLateFenceProbeArmed = TRUE,
                              .VidMmTransferBacking = staging, .VidMmTransferSize = sizeof(staging),
                              .VidMmTransferMc = 0xf40000000ULL};
    ULONG segment = SoftGpuLocalMemorySegmentId(&device);
    BOOLEAN pending;

    TransferProbe = &dma;
    dma.Initialized = TRUE;
    TransferFence = 0;
    memset(vram, 0x42, sizeof(vram));
    memset(backing, 0x9b, sizeof(backing));

    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_IO_TIMEOUT);
    CHECK(pending && TransferFence == 1 && dma.VidMmTransferUnretiredFence == 1);
    CHECK(memcmp(vram, staging, sizeof(vram)) == 0 && backing[0] == 0x9b && backing[sizeof(backing) - 1] == 0x9b);
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma));
    dma.Resetting = TRUE;
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma));
    dma.RestartReady = TRUE;
    CHECK(Ps4WddmDmaRestartFromTimeout(&dma) == STATUS_INVALID_DEVICE_STATE);
    sdma.VidMmDone = 0;
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma) && dma.VidMmTransferUnretiredFence == 1);
    sdma.VidMmDone = 1;
    CHECK(Ps4WddmDmaRetireVidMmTransfer(&dma) && dma.VidMmTransferUnretiredFence == 0);
    CHECK(backing[0] == 0x9b && backing[sizeof(backing) - 1] == 0x9b);

    CHECK(Ps4WddmDmaRestartFromTimeout(&dma) == STATUS_SUCCESS);
    sdma.VidMmDone = 2;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_SUCCESS);
    CHECK(!pending && TransferFence == 2 && memcmp(vram, backing, sizeof(vram)) == 0);
    TransferProbe = NULL;
}

static void TestVidMmSdmaPendingFenceProbe(PS4_SDMA_VIDMM_PROBE probe)
{
    static ULONG backing[PS4_WDDM_VIDMM_PROBE_BYTES / sizeof(ULONG)];
    static ULONG staging[RTL_NUMBER_OF(backing) + 1], vram[2 * RTL_NUMBER_OF(backing) + PAGE_SIZE / sizeof(ULONG)];
    const SIZE_T offset = sizeof(vram) - sizeof(backing);
    const ULONG *source = vram + offset / sizeof(*vram);
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .GartReady = TRUE,
                         .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                                            .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    BOOLEAN pending;
    const SIZE_T prefix = probe == Ps4SdmaVidMmAfterPrefix ? PAGE_SIZE / sizeof(*vram) : 0;
    const ULONGLONG unretired = prefix ? 8 : 7;

    Reset(0);
    Device.LocalMemory = (PUCHAR)vram;
    Device.LocalMemorySize = sizeof(vram);
    Device.LocalMemoryPhysical.QuadPart = 0x13f000000ULL;
    FixtureDma->Device = &Device;
    FixtureDma->Gmc = &gmc;
    FixtureDma->VidMmTransferBacking = staging;
    FixtureDma->VidMmTransferSize = sizeof(staging);
    FixtureDma->VidMmTransferMc = 0xf40000000ULL;
    const ULONG segment = SoftGpuLocalMemorySegmentId(&Device);
    CHECK(Ps4WddmDmaEnableVidMmTransfer(FixtureDma, FALSE, FALSE, probe, FALSE, FALSE) == STATUS_SUCCESS);
    FixtureDma->Initialized = TRUE;
    TransferProbe = FixtureDma;
    TransferFence = Sdma.VidMmDone = Sdma.Done = 6;
    for (SIZE_T i = 0; i < RTL_NUMBER_OF(vram); ++i)
        vram[i] = 0x31425a00 ^ (ULONG)i;
    memset(backing, 0x9b, sizeof(backing));
    staging[RTL_NUMBER_OF(backing)] = 0x12345678;

    CHECK(Ps4WddmDmaTransferPlacement(FixtureDma, segment, offset, backing, sizeof(backing), FALSE, NULL,
                                     &pending) == STATUS_IO_TIMEOUT);
    CHECK(pending && FixtureDma->VidMmTransferUnretiredFence == unretired &&
          FixtureDma->VidMmPendingFenceProbeSubmitted == probe && !FixtureDma->VidMmPendingFenceProbeArmed &&
          FixtureDma->VidMmPendingFenceProbeVramOffset == offset);
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(FixtureDma));
    CHECK(Ps4WddmDmaTransferPlacement(FixtureDma, segment, 0, backing, sizeof(backing), FALSE, NULL,
                                     &pending) == STATUS_NOT_SUPPORTED && !pending);
    CHECK(TransferFence == unretired);

    Device.Resetting = TRUE;
    TransferProbe = NULL;
    DrainSdmaStatus = STATUS_DEVICE_BUSY;
    SdmaRecoveryStatus = STATUS_SUCCESS;
    CHECK(Ps4WddmDmaResetFromTimeout(FixtureDma, &Device, &Gfx, &Sdma) == STATUS_SUCCESS);
    CHECK(SdmaRecoveryAttempts == 1 && Sdma.Done == 6 && Sdma.VidMmDone == unretired - 1);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_INVALID_DEVICE_STATE);
    CHECK(Ps4WddmDmaRetireVidMmTransfer(FixtureDma));
    CHECK(!FixtureDma->VidMmPendingFenceProbeSubmitted && !FixtureDma->VidMmTransferUnretiredFence);
    for (SIZE_T i = 0; i < RTL_NUMBER_OF(backing); ++i)
        CHECK(staging[i] == (i < prefix ? source[i] : PS4_WDDM_VIDMM_PROBE_CANARY) &&
              backing[i] == 0x9b9b9b9b);
    CHECK(staging[RTL_NUMBER_OF(backing)] == 0x12345678);
    CHECK(Ps4WddmDmaRestartFromTimeout(FixtureDma) == STATUS_SUCCESS);

    TransferProbe = FixtureDma;
    Sdma.VidMmDone = unretired + 1;
    CHECK(Ps4WddmDmaTransferPlacement(FixtureDma, segment, offset, backing, sizeof(backing), FALSE, NULL,
                                     &pending) == STATUS_SUCCESS);
    CHECK(!pending && TransferFence == unretired + 1 && memcmp(source, backing, sizeof(backing)) == 0);
    TransferProbe = NULL;
}

static SIZE_T TestCopyFromBacking(PVOID destination, const VOID *source, SIZE_T length)
{
    CHECK(destination == TransferProbe->VidMmTransferBacking && TransferFence == 6);
    memcpy(destination, source, length);
    return length;
}

static void TestVidMmSdmaRam(void)
{
    ULONG slab[8 * PAGE_SIZE / sizeof(ULONG)], staging[4 * PAGE_SIZE / sizeof(ULONG)];
    ULONG vram[4 * PAGE_SIZE / sizeof(ULONG)], backing[PAGE_SIZE / sizeof(ULONG)];
    const SIZE_T offset = sizeof(slab) - sizeof(backing);
    PUCHAR ram = (PUCHAR)slab + offset;
    HW_RING sdma = {.VidMmDone = 6};
    SOFTGPU_DEVICE device = {
        .FrameBuffer = (PUCHAR)slab, .FrameBufferPhys = {0x20000000}, .FrameBufferSize = sizeof(slab),
        .LocalMemory = (PUCHAR)vram, .LocalMemorySize = sizeof(vram),
        .LocalMemoryPhysical = {0x13f000000ULL}
    };
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve = {.CpuPhys = 0x13f000000ULL,
                          .GpuMcAddr = 0xf3f000000ULL, .Size = sizeof(vram)}};
    PS4_WDDM_DMA_STATE dma = {
        .Enabled = TRUE, .Device = &device, .Gmc = &gmc, .Sdma = &sdma,
        .SlabPhysBase = 0x20000000, .SlabSize = sizeof(slab),
        .SlabGart = {.GpuMcAddr = 0xf40000000ULL, .Size = sizeof(slab)},
        .VidMmTransferBacking = staging, .VidMmTransferSize = sizeof(staging),
        .VidMmTransferMc = 0xf40100000ULL
    };
    const ULONG segment = SOFTGPU_SEGMENT_ID;
    BOOLEAN pending;

    TransferProbe = &dma;
    TransferFence = 0;
    memset(slab, 0x2a, sizeof(slab));
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, backing, TRUE) == STATUS_SUCCESS && TransferFence == 6);
    CHECK(TransferLastDst == dma.VidMmTransferMc &&
          TransferLastSrc == dma.VidMmTransferMc + sizeof(staging) - PAGE_SIZE);
    for (unsigned i = 0; i < RTL_NUMBER_OF(slab); ++i)
        CHECK(slab[i] == 0x2a2a2a2a);
    CHECK(!dma.VidMmRamTransferEnabled && !dma.VidMmTransferCompletedDirections);
    CHECK(dma.VidMmRamTiming[0].Count == 0 && dma.VidMmRamTiming[1].Count == 0);
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset, backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED && !pending && TransferFence == 6);

    dma.VidMmTransferQualified = dma.VidMmRamTransferEnabled = TRUE;
    dma.VidMmRamDownloadOnly = TRUE;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset, backing, sizeof(backing), TRUE,
                                     TestCopyFromBacking, &pending) == STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 6 && dma.VidMmRamTiming[1].Count == 0 && *ram == 0x2a);
    dma.VidMmRamDownloadOnly = FALSE;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset + 1, backing, sizeof(backing), TRUE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED && !pending && TransferFence == 6);
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, 0, slab, sizeof(slab), TRUE, NULL, &pending) ==
          STATUS_NOT_SUPPORTED && !pending && TransferFence == 6);
    for (unsigned i = 0; i < RTL_NUMBER_OF(backing); ++i)
        backing[i] = 0x386ff874 ^ i;
    sdma.VidMmDone = 7;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset, backing, sizeof(backing), TRUE,
                                     TestCopyFromBacking, &pending) == STATUS_SUCCESS && !pending);
    CHECK(TransferLastDst == dma.SlabGart.GpuMcAddr + offset && TransferLastSrc == dma.VidMmTransferMc);
    CHECK(!memcmp(ram, backing, sizeof(backing)) && ram[-1] == 0x2a);
    CHECK(dma.VidMmTransferCompletedDirections == 4);

    memset(backing, 0x15, sizeof(backing));
    dma.VidMmRamDownloadOnly = TRUE;
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset, backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_IO_TIMEOUT && pending);
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma));
    CHECK(Ps4WddmDmaTransferPlacement(&dma, SoftGpuLocalMemorySegmentId(&device), 0,
                                     backing, sizeof(backing), TRUE, NULL, &pending) == STATUS_NOT_SUPPORTED);
    CHECK(!pending && TransferFence == 8);
    CHECK(dma.VidMmRamTiming[0].Count == 0 && dma.VidMmRamTiming[1].Count == 1);
    sdma.VidMmDone = 9;
    CHECK(Ps4WddmDmaRetireVidMmTransfer(&dma));
    for (unsigned i = 0; i < RTL_NUMBER_OF(backing); ++i)
        CHECK(backing[i] == 0x15151515);
    CHECK(Ps4WddmDmaTransferPlacement(&dma, segment, offset, backing, sizeof(backing), FALSE, NULL, &pending) ==
          STATUS_SUCCESS && !pending);
    CHECK(TransferLastDst == dma.VidMmTransferMc && TransferLastSrc == dma.SlabGart.GpuMcAddr + offset);
    CHECK(!memcmp(ram, backing, sizeof(backing)) && dma.VidMmTransferCompletedDirections == 12);
    for (unsigned i = 0; i < RTL_NUMBER_OF(dma.VidMmRamTiming); ++i)
    {
        const PS4_WDDM_VIDMM_RAM_TIMING *timing = &dma.VidMmRamTiming[i];
        CHECK(timing->Count == 1 && timing->Bytes == sizeof(backing));
        CHECK(timing->StreamedBytes == (i ? sizeof(backing) : 0));
        CHECK(timing->Lock100ns != 0 && timing->Copy100ns != 0 && timing->Fence100ns != 0);
        CHECK(timing->Total100ns >= timing->Lock100ns + timing->Copy100ns + timing->Fence100ns);
    }

    /* A fresh boot that loses the qualification download retains private
     * staging, with the published slab still untouched. */
    TransferFence = 0;
    sdma.VidMmDone = 5;
    dma.VidMmTransferQualified = dma.VidMmRamTransferEnabled = FALSE;
    memset(slab, 0x7b, sizeof(slab));
    CHECK(Ps4WddmDmaQualifyVidMmTransfer(&dma, backing, TRUE) == STATUS_IO_TIMEOUT);
    CHECK(TransferFence == 6 && dma.VidMmTransferUnretiredFence == 6 &&
          TransferLastDst == dma.VidMmTransferMc &&
          TransferLastSrc == dma.VidMmTransferMc + sizeof(staging) - PAGE_SIZE);
    CHECK(!Ps4WddmDmaRetireVidMmTransfer(&dma) && !dma.VidMmRamTransferEnabled);
    for (unsigned i = 0; i < RTL_NUMBER_OF(slab); ++i)
        CHECK(slab[i] == 0x7b7b7b7b);
    TransferProbe = NULL;
}

int main(void)
{
    TestWddmTimes();
    TestLocalResourceTranslation();
    TestLocalMemoryPaging();
    TestVidMmSdmaLateRetirement();
    TestVidMmSdmaQualification();
    TestVidMmDirectWcProbe(PS4_WDDM_VIDMM_PROBE_BYTES);
    TestVidMmDirectWcProbe(PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES);
    TestVidMmDirectWcUpload(PS4_WDDM_VIDMM_PROBE_BYTES);
    TestVidMmDirectWcUpload(PS4_WDDM_VIDMM_LARGE_UPLOAD_BYTES);
    TestVidMmSdmaAdmissionRequiresDrain();
    TestVidMmSdmaStartupRetry();
    TestVidMmSdmaLateFenceProbe();
    TestVidMmSdmaPendingFenceProbe(Ps4SdmaVidMmBeforeFetch);
    TestVidMmSdmaPendingFenceProbe(Ps4SdmaVidMmAfterPrefix);
    TestVidMmSdmaRam();
    TestQueryWddmState();
    TestDpcRetireBudget();
    TestFailedDrainRetainsOwnership();
    TestFailedSlabDetachRetainsOwnership();
    TestFailedGttFreeRetainsOwnership();
    TestGartQuarantineBlocksShutdown();
    TestWarmRestartKeepsDmaBacking();
    TestWarmRestartRejectsGartQuarantine();
    TestSuccessfulDrainAllowsSingleRestart();
    TestFailedGfxDrainUsesEngineReset();
    TestFailedGfxResetRetainsOwnership();
    TestResumeAfterPower();
    TestPreemptionUsesResetAndNotify();
    TestPreemptionDrainsEngineWaits();
    TestPreemptionRejectsUnpublishedCompletedPrefix();
    TestPreemptionNotificationFailureLeavesNodeQuiesced();
    TestResetEngineReturnsAbortedFence();
    TestDrainWaitsForAdmittedVidMmCopy();
    TestTdrRetiresCancelledVidMmCopy();
    TestEmptyQueue();
    TestFifoAndRetry();
    TestPartialAndHandoff();
    TestEngineWaitPump();
    TestFaultAndResetGate();
    TestGartQuarantineStopsQueuedWork();
    TestGartQuarantineAdmission();
    TestFaultWaitsForPriorCompletionNotification();
    TestPartialEmitFault();
    TestPrivateSlotRetry();
    TestVblankWithPendingDma();
    TestVolumeBlitSpans();
    TestVolumeMipLayout();
    TestMrtDraw();
    TestGeometryMrtRecord();
    TestLayeredGeometryDraw();
    TestViewportArrayDraw();
    TestExtendedVertexBindings();
    TestSeparateVsSrvs();
    TestPixelUavDescriptors();
    TestSeparateVsSrvsProbe();
    TestLargeBlt();
    TestLargeRenderTargets();
    TestCsCounterBindings();
    TestNoSamplesDraw();
    TestTwoSidedStencil();
    TestIndexCut();
    TestWideInterpolation();
    TestEarlyDepthStencil();
    TestIntegerRenderTargetFormats();
    TestSamplerAnisotropy();
    TestDepthBias();
    TestAdjacency();
    TestD32S8Span();
    TestSrvPitchSpan();
    TestGpuTimestamp();
    TestPipelineStatsTransport();
    TestPipelineStatsAccumulation();
    TestTimestampFrequency();
    TestConditionalExecutionProbe();
    TestOcclusionProbeOrdering();
    TestOcclusionProbeDrawSequence();
    TestPredicatedDrawRecord();
    TestPredicatedLinearCopy();
    TestPredicatedRectCopy();
    TestPredicatedDrawPackets();
    TestMsaaAndResolvePackets();
    TestPrivateMsaaColorTarget();
    TestMsaaMrt();
    TestPrivateMsaaDepthLayout();
    TestNativeZ24Precision();
    TestPrivateMsaaDepthSrvDescriptor();
    TestMsaaD32S8Srvs();
    TestPrivateResolveIb();
    TestPrivateArrayRelocation();
    TestPrivateArrayCopyPlan();
    TestSlicedMsaaSrv();
    TestSlicedMsaaSrvFormats();
    TestMsaaIntegerClearPacking();
    TestTypedMsaaColorPackets();
    TestExtendedMsaaFormats();
    TestOpaqueMsaaFormats();
    TestOcclusionReductionRecord();
    TestResolveReadback();
    TestResolveNonuniformSamples();
    TestGeometryAndStreamOutputPackets();
    TestVsStreamOutputProbePackets();
    TestV8StreamOutput();
    TestV13StreamOutput();
    TestV15AndDrawAutoRecords();
    TestV11PointGs();
    TestGeometryGsQualificationGate();
    TestV18Tess();
    TestTessGeometry();
    TestTessLayouts();
    TestDrawAutoZpass();
    TestTessellationPackets();
    TestTessTriProbePackets();
    TestTessTriBacking();
    TestAdvancedProbes();
    TestGeometryGsProbe();
    TestGsSoProbe();
    TestDispatchPipelineStats();
    TestCustomBorderSampler();
    TestNativeMip2dSrv();
    TestNativeMipsSrv();
    TestBcTiledSrv();
    TestLuminanceSrv();
    TestStencilSrv();
    TestDepthMipsSrv();
    TestBgrxSrgbSrv();
    TestRgb32BufferSrv();
    TestExtraImageSrvs();
    TestExtendedSrvTables();
    puts("PASS: DMA ordering, retries, volume layouts, MRT, CS counters, 1x draws, indexed cuts, early depth/stencil and integer RTVs");
    return 0;
}
