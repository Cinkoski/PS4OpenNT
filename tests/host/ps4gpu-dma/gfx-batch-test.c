/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run the batching of WDDM draws over a scripted GFX ring
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _In_reads_(n)
#define _Inout_
#define _Out_
#define _Out_writes_(n)
#define FALSE 0
#define TRUE 1
#define VOID void
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_BUSY ((NTSTATUS)0x80000011)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3)
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define STATUS_INVALID_ADDRESS ((NTSTATUS)0xC0000141)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
#define RtlEqualMemory(a, b, n) (memcmp(a, b, n) == 0)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define KeMemoryBarrier() ((void)0)
#define KeAcquireSpinLock(lock, irql) ((void)(lock), *(irql) = 0)
#define KeReleaseSpinLock(lock, irql) ((void)(lock), (void)(irql))
#define InterlockedExchange(target, value) __sync_lock_test_and_set(target, value)
#define InterlockedCompareExchange(target, value, comparand) __sync_val_compare_and_swap(target, comparand, value)
#define InterlockedIncrement64(target) __sync_add_and_fetch(target, 1)
#define InterlockedAdd64(target, value) __sync_add_and_fetch(target, value)
#define Ps4GpuLog(...) ((void)0)
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)

typedef void *PVOID;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN, KIRQL;
typedef uint16_t USHORT;
typedef int32_t LONG, NTSTATUS;
typedef uint32_t ULONG, *PULONG;
typedef int64_t LONG64;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef size_t SIZE_T;

#include <ps4/ps4_wddm_3d_ext.h>

#define SLOTS 32UL
#define PS4_WDDM_GFX_IB_SLOT_SIZE 256UL
#define SLOT_MC 0x100000ULL

/* Driver types */

typedef enum { Ps4WddmEngineNone, Ps4WddmEngineSdma, Ps4WddmEngineGfx } PS4_WDDM_ENGINE;
typedef struct { int Unused; } PS4_WDDM_3D_ADDRS, PS4_WDDM_3D_MRT, PS4_GFX7_MSAA_DRAW_PROBE, PS4_GFX7_MSAA_DEPTH;
typedef struct { ULONG Ih; } PS4_GMC7_STATE, *PPS4_GMC7_STATE;
typedef struct { BOOLEAN Enabled; } IH;
typedef struct { int RingLock; BOOLEAN Ready; ULONGLONG NextFence; ULONG FenceWbSlot; } PS4_GFX7_RING, *PPS4_GFX7_RING;
typedef struct { PPS4_GMC7_STATE Gmc; BOOLEAN Initialized; PS4_GFX7_RING GfxRing; IH *Ih; } PS4_GFX7_STATE, *PPS4_GFX7_STATE;
typedef struct
{
    volatile LONG BaseStateInitialized, WddmNeedsClearState;
    BOOLEAN ExperimentalSrvExtEnabled, GfxBufferCopies;
    volatile LONG64 ComputeCount;
} PS4_GFX3D_STATE;
typedef struct
{
    PPS4_GFX7_STATE Gfx;
    PS4_GFX3D_STATE *Gfx3d;
    struct { PVOID CpuVa; ULONGLONG GpuMcAddr; } GfxIbPool;
    ULONG GfxIbSlotCount, GfxIbNextSlot;
    ULONGLONG GfxIbSlotFence[SLOTS], LastGfxFence;
    BOOLEAN Gfx3dReady;
    ULONG GfxBatchMode;
    PS4_WDDM_GFX_BATCH GfxBatch;
    volatile LONG LoggedFirstGfx3dDraw, LoggedFirstBoGfx3dDraw;
    volatile LONG64 HwGfx3dSubmits, HwGfx3dDraws, HwGfx3dClears, HwGfx3dBlts;
} PS4_WDDM_DMA_STATE, *PPS4_WDDM_DMA_STATE;

static PS4_GMC7_STATE Gmc;
static IH Ih = {TRUE};
static PS4_GFX7_STATE Gfx;
static PS4_GFX3D_STATE Gfx3d;
static PS4_WDDM_DMA_STATE Wddm;
static UCHAR Pool[SLOTS * PS4_WDDM_GFX_IB_SLOT_SIZE];

/* What the ring got: H = HDP flush, W = wait for a fence in memory, a letter = the IB of
 * that record, S = surface sync, F = fence. A lower case letter is an IB that lost its flush at the end. */
static char Trace[1024];
static ULONGLONG Completed;
static ULONG FreeSubmits, OglBeforeBuild, Builds, ClearStates, Reserved, WaitRef;
static ULONGLONG WaitAddress;

static VOID Emit(char Event)
{
    size_t Length = strlen(Trace);
    CHECK(Length + 1 < sizeof(Trace));
    Trace[Length] = Event;
    Trace[Length + 1] = 0;
}

static VOID Ps4Gfx7EmitHdpFlush(PPS4_GFX7_RING Ring, BOOLEAN Compute) { CHECK(!Compute); Emit('H'); }
static VOID Ps4Gfx7EmitWaitMemGe(PPS4_GFX7_RING Ring, BOOLEAN Compute, ULONGLONG Address, ULONG Ref)
{
    CHECK(!Compute);
    WaitAddress = Address;
    WaitRef = Ref;
    Emit('W');
}
static VOID Ps4Gfx7EmitSurfaceSync(PPS4_GFX7_RING Ring, BOOLEAN Compute) { CHECK(!Compute); Emit('S'); }
static VOID Ps4Gfx7EmitIb(PPS4_GFX7_RING Ring, BOOLEAN Compute, ULONGLONG Mc, ULONG Dwords, ULONG Vmid)
{
    const ULONG *Ib = (const ULONG *)(Pool + (Mc - SLOT_MC));

    CHECK(!Compute && !Vmid && (Dwords == 32 || Dwords == 23));
    ClearStates += Ib[1];
    if (Ib[1])
        Emit('!');
    Emit((char)(Dwords == 32 ? Ib[0] : Ib[0] + 'a' - 'A'));
}
static VOID Ps4Gfx7EmitFence(PPS4_GFX7_RING Ring, BOOLEAN Compute, ULONGLONG Address, ULONGLONG Fence, BOOLEAN Interrupt)
{
    CHECK(!Compute && Interrupt && Fence == Ring->NextFence + 1);
    Emit('F');
}
static VOID Ps4Gfx7RingCommit(PPS4_GFX7_STATE State, BOOLEAN Compute, ULONGLONG Fence)
{
    State->GfxRing.NextFence = Fence;
    if (FreeSubmits)
        --FreeSubmits;
}
static BOOLEAN Ps4Gfx7RingHasSpaceLocked(PPS4_GFX7_STATE State, BOOLEAN Compute, ULONG Dwords)
{
    CHECK(Dwords >= 48 && Dwords <= 48 + 15 * 9 + 12);
    Reserved = Dwords;
    return FreeSubmits != 0;
}
static NTSTATUS Ps4Gmc7AcquireDmaAdmissionStatus(PPS4_GMC7_STATE State) { return STATUS_SUCCESS; }
static VOID Ps4Gmc7ReleaseDmaAdmission(PPS4_GMC7_STATE State) { }
static ULONGLONG Ps4Gmc7WbGpuAddr(PPS4_GMC7_STATE State, ULONG Slot) { return 0x1000; }
static ULONGLONG Ps4Gfx7QueryCompletedFence(PPS4_GFX7_STATE State, BOOLEAN Compute) { return Completed; }
static VOID Ps4WddmTimesStartLocked(PPS4_WDDM_DMA_STATE State) { }

static PS4_WDDM_ENGINE Ps4Wddm3dCmdTargetEngine(const PS4_WDDM_3D_CMD *Cmd)
{
    return Cmd->Op == PS4_3D_OP_COPY_2D || Cmd->Op == PS4_3D_OP_COPY_LINEAR ? Ps4WddmEngineSdma : Ps4WddmEngineGfx;
}
static VOID Ps4WddmCopyDirectBo3dAddrs(const PS4_WDDM_3D_CMD *Cmd, PS4_WDDM_3D_ADDRS *Addrs) { }
static BOOLEAN Ps4WddmTranslate3dAddrs(const PS4_WDDM_DMA_STATE *State, const PS4_WDDM_3D_CMD *Cmd,
    PS4_WDDM_3D_ADDRS *Addrs, PS4_WDDM_3D_MRT *Mrt, PS4_GFX7_MSAA_DRAW_PROBE *Msaa, PS4_GFX7_MSAA_DEPTH *Depth)
{
    return Cmd->VertexOrIndexCount != 'X';
}
static NTSTATUS Ps4WddmBuildExtSrvTables(const PS4_WDDM_DMA_STATE *State, const PS4_WDDM_3D_CMD *Cmd, PVOID Slot)
{
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gfx3dBuildWddmCmdIb(PS4_GFX3D_STATE *State, const PS4_WDDM_3D_CMD *Cmd,
    const PS4_WDDM_3D_ADDRS *Addrs, BOOLEAN D3dDraw, PVOID Slot, ULONGLONG SlotMc, ULONG SlotSize,
    PULONGLONG IbMc, PULONG Dwords)
{
    PULONG Ib = (PULONG)((PUCHAR)Slot + 64);

    if (Cmd->VertexOrIndexCount == 'N') /* Draws nothing. */
        return STATUS_SUCCESS;
    ++Builds;
    Ib[0] = Cmd->VertexOrIndexCount;
    Ib[1] = InterlockedExchange(&State->WddmNeedsClearState, 0) != 0;
    /* ps4ogl submits while the batch grows. */
    if (OglBeforeBuild != 0 && --OglBeforeBuild == 0)
        State->WddmNeedsClearState = 1;
    *IbMc = SlotMc + 64;
    *Dwords = 32;
    return STATUS_SUCCESS;
}

/* The rules themselves are part of gfx3d-probe-test.c. Here InstanceCount names the
 * targets of a draw, 0 is a draw that may not overlap, and Topology 9 is no plain one. */
static BOOLEAN Ps4Gfx3dIsPlainRecord(const PS4_WDDM_3D_CMD *Cmd)
{
    return (Cmd->Op == PS4_3D_OP_DRAW && Cmd->Topology != 9) || Cmd->Op == PS4_3D_OP_CLEAR_RTV;
}
static BOOLEAN Ps4Gfx3dGetDrawTargets(const PS4_WDDM_3D_CMD *Cmd, PPS4_GFX3D_TARGETS Targets)
{
    memset(Targets, 0, sizeof(*Targets));
    Targets->Slots[0].Address = Cmd->InstanceCount;
    return Cmd->Op == PS4_3D_OP_DRAW && Cmd->InstanceCount != 0;
}
static BOOLEAN Ps4Gfx3dJoinDraws(const ULONG *PreviousIb, PULONG PreviousDwords, PULONG NextIb, ULONG NextDwords)
{
    CHECK(*PreviousDwords == 32 && NextDwords == 32 && PreviousIb != NextIb);
    if (NextIb[1])
        return FALSE;
    *PreviousDwords = 23;
    return TRUE;
}

/* Driver functions */

/* A..Z: draw to target 1; after '2', to target 2; after '0', without overlap. '-' clears,
 * '+' is a dispatch, '?' a draw with a query, '=' an SDMA copy, '~' a buffer copy. */
static ULONG Script(PS4_WDDM_3D_CMD *Cmds, const char *Records)
{
    ULONG Count = 0, Target = 1;

    for (; *Records; ++Records)
    {
        PS4_WDDM_3D_CMD *Cmd = &Cmds[Count];

        if (*Records >= '0' && *Records <= '9')
        {
            Target = *Records - '0';
            continue;
        }
        memset(Cmd, 0, sizeof(*Cmd));
        Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
        Cmd->Size = sizeof(*Cmd);
        Cmd->Op = *Records == '-' ? PS4_3D_OP_CLEAR_RTV : *Records == '+' ? PS4_3D_OP_DISPATCH :
                  *Records == '=' ? PS4_3D_OP_COPY_2D : *Records == '~' ? PS4_3D_OP_COPY_LINEAR : PS4_3D_OP_DRAW;
        if (*Records == '~')
        {
            Cmd->SrcAddress = 0x10000;
            Cmd->DstAddress = 0x20000;
            Cmd->CopyWidth = 256;
        }
        Cmd->Topology = *Records == '?' ? 9 : 0;
        Cmd->VertexOrIndexCount = *Records;
        Cmd->InstanceCount = Target;
        if (*Records == '*')
            Cmd->Magic = 0;
        ++Count;
    }
    return Count;
}

static PS4_WDDM_3D_CMD Cmds[64];
static ULONG Next;

static NTSTATUS Resume(ULONG First, ULONG Count)
{
    PS4_WDDM_ENGINE Engine;
    ULONGLONG Fence;
    ULONG NextOffset;
    NTSTATUS Status;

    Trace[0] = 0;
    Status = Ps4WddmTryEmit3dGfxRunLocked(&Wddm, (const UCHAR *)Cmds, First * sizeof(Cmds[0]),
                                          Count * sizeof(Cmds[0]), &Engine, &Fence, &NextOffset);
    CHECK(Wddm.GfxBatch.Count == 0 && NextOffset % sizeof(Cmds[0]) == 0);
    CHECK((Engine == Ps4WddmEngineGfx) == (Status == STATUS_SUCCESS && Trace[0] != 0));
    CHECK(Engine != Ps4WddmEngineGfx || (Fence == Gfx.GfxRing.NextFence && Fence == Wddm.LastGfxFence));
    Next = NextOffset / sizeof(Cmds[0]);
    return Status;
}

static ULONG Setup(ULONG Mode, BOOLEAN Busy, const char *Records)
{
    memset(&Wddm, 0, sizeof(Wddm));
    memset(&Gfx, 0, sizeof(Gfx));
    memset(&Gfx3d, 0, sizeof(Gfx3d));
    Gfx.Gmc = &Gmc;
    Gfx.Ih = &Ih;
    Gfx.Initialized = Gfx.GfxRing.Ready = TRUE;
    Gfx.GfxRing.NextFence = Wddm.LastGfxFence = 10;
    Completed = Busy ? 9 : 10;
    Wddm.Gfx = &Gfx;
    Wddm.Gfx3d = &Gfx3d;
    Wddm.Gfx3dReady = TRUE;
    Wddm.GfxIbPool.CpuVa = Pool;
    Wddm.GfxIbPool.GpuMcAddr = SLOT_MC;
    Wddm.GfxIbSlotCount = SLOTS;
    Wddm.GfxBatchMode = Mode;
    FreeSubmits = 100;
    OglBeforeBuild = Builds = ClearStates = 0;
    return Script(Cmds, Records);
}

static VOID Expect(ULONG Mode, BOOLEAN Busy, const char *Records, const char *Expected)
{
    ULONG Count = Setup(Mode, Busy, Records);

    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == Count);
    if (strcmp(Trace, Expected) != 0)
    {
        fprintf(stderr, "mode %u %s: %s instead of %s\n", Mode, Records, Trace, Expected);
        exit(1);
    }
}

/* SDMA keeps the copies that CP DMA cannot do or should not do. */
static VOID TestCopyLimits(const PS4_WDDM_3D_CMD *Copy)
{
    static const struct { ULONGLONG Src, Dst; ULONG Bytes; BOOLEAN Gfx; } Cases[] = {
        {0x10000, 0x10100, 256, TRUE}, {0x10100, 0x10000, 256, TRUE}, {0x10000, 0x100fc, 256, FALSE},
        {0x100fc, 0x10000, 256, FALSE}, {0x10000, 0x10000, 256, FALSE}, {0x10000, 0x20000, 0, FALSE},
        {0, 0x20000, 256, FALSE}, {0x10000, 0, 256, FALSE}, {0x10001, 0x20000, 256, FALSE},
        {0x10000, 0x20002, 256, FALSE}, {0x10000, 0x20000, 255, FALSE},
        {0x100000, 0x200000, PS4_WDDM_GFX_COPY_MAX_BYTES, TRUE},
        {0x100000, 0x200000, PS4_WDDM_GFX_COPY_MAX_BYTES + 4, FALSE}};
    PS4_WDDM_3D_CMD Cmd = *Copy;
    ULONG i;

    for (i = 0; i < sizeof(Cases) / sizeof(Cases[0]); ++i)
    {
        Cmd.SrcAddress = Cases[i].Src;
        Cmd.DstAddress = Cases[i].Dst;
        Cmd.CopyWidth = Cases[i].Bytes;
        CHECK(Ps4WddmRecordEngine(&Wddm, &Cmd) == (Cases[i].Gfx ? Ps4WddmEngineGfx : Ps4WddmEngineSdma));
    }
}

/* The wait is behind the HDP flush and in front of the first IB, with room of its own. */
static VOID TestRingWait(VOID)
{
    const PS4_GFX7_IB Ibs[2] = {{SLOT_MC, 32, FALSE}, {SLOT_MC, 32, FALSE}};
    ULONGLONG Fence = 0;

    (VOID)Setup(0, FALSE, "");
    ((PULONG)Pool)[0] = 'A';
    ((PULONG)Pool)[1] = 0;
    Trace[0] = 0;
    CHECK(Ps4Gfx7SubmitIbsNonBlocking(&Gfx, Ibs, 2, 0, 0, &Fence) == STATUS_SUCCESS);
    CHECK(!strcmp(Trace, "HASASF") && Reserved == 48 + 9 && Fence == 11);
    Trace[0] = 0;
    CHECK(Ps4Gfx7SubmitIbsNonBlocking(&Gfx, Ibs, 2, 0x2004, 77, &Fence) == STATUS_SUCCESS);
    CHECK(!strcmp(Trace, "HWSASASF") && Reserved == 48 + 9 + 12 && Fence == 12);
    CHECK(WaitAddress == 0x2004 && WaitRef == 77);
    Trace[0] = 0;
    CHECK(Ps4Gfx7SubmitIbsNonBlocking(&Gfx, Ibs, 2, 0x2002, 77, &Fence) == STATUS_INVALID_PARAMETER);
    FreeSubmits = 0;
    CHECK(Ps4Gfx7SubmitIbsNonBlocking(&Gfx, Ibs, 2, 0x2004, 77, &Fence) == STATUS_DEVICE_BUSY);
    CHECK(!Trace[0] && Gfx.GfxRing.NextFence == 12);
}

int main(void)
{
    ULONG Count, i;

    TestRingWait();

    /* Without the switch, every record has the ring packets it always had. */
    Expect(0, TRUE, "ABC-+D", "HASFHBSFHCSFH-SFH+SFHDSF");
    CHECK(Wddm.HwGfx3dDraws == 5 && Wddm.HwGfx3dClears == 1 && Gfx3d.ComputeCount == 1);
    CHECK(Wddm.GfxIbNextSlot == 6 && Wddm.GfxIbSlotFence[0] == 11 && Wddm.GfxIbSlotFence[5] == 16);

    /* One fence, all flushes. */
    Expect(1, TRUE, "ABC-D", "HASBSCS-SDSF");
    CHECK(Wddm.HwGfx3dDraws == 4 && Wddm.HwGfx3dClears == 1 && Wddm.HwGfx3dSubmits == 1);
    CHECK(Wddm.GfxIbNextSlot == 5 && Wddm.GfxIbSlotFence[0] == 11 && Wddm.GfxIbSlotFence[4] == 11 &&
          Wddm.GfxIbSlotFence[5] == 0);

    /* An idle GPU does not wait for a full batch. */
    Expect(1, FALSE, "ABCDEFGHI", "HASFHBSCSFHDSESFSGSFHHSISF");

    /* Records with other hazards have a submission of their own. */
    Expect(2, TRUE, "AB?CD+EF", "HaBSFH?SFHcDSFH+SFHeFSF");

    /* Only draws with equal targets lose the flush between them, and never the last one. */
    Expect(2, TRUE, "ABC", "HabCSF");
    Expect(2, TRUE, "AB2CD1E", "HaBScDSESF");
    Expect(2, TRUE, "A0B1CD", "HASBScDSF");
    Expect(2, TRUE, "A-B", "HAS-SBSF");
    Expect(2, TRUE, "ANB", "HaBSF");
    Expect(2, TRUE, "NN", "");

    /* A batch is full after 16 records. */
    Expect(2, TRUE, "ABCDEFGHIJKLMOPQRS", "HabcdefghijklmopQSFHrSSF");

    /* The run ends at a copy. */
    Count = Setup(1, TRUE, "AB=C");
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 2 && !strcmp(Trace, "HASBSF"));

    /* So it does at a buffer copy, unless that may use CP DMA on this ring. */
    Count = Setup(1, TRUE, "AB~C");
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 2 && !strcmp(Trace, "HASBSF"));
    CHECK(Ps4WddmRecordEngine(&Wddm, &Cmds[2]) == Ps4WddmEngineSdma);
    Count = Setup(1, TRUE, "AB~C");
    Gfx3d.GfxBufferCopies = TRUE;
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 4 && !strcmp(Trace, "HASBSFH~SFHCSF"));
    CHECK(Ps4WddmRecordEngine(&Wddm, &Cmds[2]) == Ps4WddmEngineGfx);
    Wddm.Gfx3dReady = FALSE;
    CHECK(Ps4WddmRecordEngine(&Wddm, &Cmds[2]) == Ps4WddmEngineSdma);
    Wddm.Gfx3dReady = TRUE;
    TestCopyLimits(&Cmds[2]);

    /* A full ring gives the whole batch back, and the retry builds it again. */
    Count = Setup(2, TRUE, "ABCD");
    Gfx3d.WddmNeedsClearState = 1;
    FreeSubmits = 0;
    CHECK(Resume(0, Count) == STATUS_DEVICE_BUSY && Next == 0 && !Trace[0]);
    CHECK(Wddm.GfxIbNextSlot == 0 && Wddm.GfxIbSlotFence[0] == 0 && Wddm.HwGfx3dDraws == 0);
    FreeSubmits = 1;
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 4 && !strcmp(Trace, "H!abcDSF"));

    Count = Setup(1, TRUE, "AB?CD");
    FreeSubmits = 2;
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 3 && !strcmp(Trace, "HASBSFH?SF"));
    FreeSubmits = 100;
    CHECK(Resume(Next, Count) == STATUS_SUCCESS && Next == 5 && !strcmp(Trace, "H!CSDSF"));
    CHECK(Wddm.GfxIbNextSlot == 5 && Wddm.HwGfx3dDraws == 5);

    /* The pool runs out in the middle of a batch. */
    Count = Setup(1, TRUE, "ABCD");
    Wddm.GfxIbNextSlot = SLOTS - 1;
    Wddm.GfxIbSlotFence[1] = 10;
    CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 2 && !strcmp(Trace, "HASBSF"));
    CHECK(Wddm.GfxIbNextSlot == 1 && Wddm.GfxIbSlotFence[SLOTS - 1] == 11 && Wddm.GfxIbSlotFence[0] == 11);
    CHECK(Resume(Next, Count) == STATUS_DEVICE_BUSY && Next == 2 && !Trace[0]);
    Completed = 11;
    CHECK(Resume(Next, Count) == STATUS_SUCCESS && Next == 4 && !strcmp(Trace, "HCSFHDSF"));

    /* The records in front of a bad one still run, with a fence on their slots. */
    Count = Setup(1, TRUE, "ABX");
    CHECK(Resume(0, Count) == STATUS_INVALID_ADDRESS && !strcmp(Trace, "HASBSF"));
    CHECK(Wddm.GfxIbNextSlot == 2 && Wddm.LastGfxFence == 11);
    Count = Setup(1, TRUE, "AB*");
    CHECK(Resume(0, Count) == STATUS_INVALID_PARAMETER && !strcmp(Trace, "HASBSF"));

    /* ps4ogl uses the ring during a batch: the first record behind it has the CLEAR_STATE. */
    for (i = 1; i <= 4; ++i)
    {
        Count = Setup(2, TRUE, "ABCD");
        OglBeforeBuild = i;
        CHECK(Resume(0, Count) == STATUS_SUCCESS && Next == 4 && ClearStates == 1);
        CHECK(i == 1 ? !strcmp(Trace, "HASFH!bcDSF") : !strncmp(Trace, "H!ASF", 5));
    }

    printf("PASS: draw batches\n");
    return 0;
}
