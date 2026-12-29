/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run the GFX7 probes with the real command builder and slot sizes
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define _In_
#define _In_z_
#define _In_opt_
#define _In_reads_(n)
#define _In_reads_opt_(n)
#define _In_reads_bytes_(n)
#define _Inout_
#define _Inout_opt_
#define _Inout_updates_(n)
#define _Inout_updates_bytes_(n)
#define _Out_
#define _Out_opt_
#define _Out_writes_(n)
#define _Out_writes_all_(n)
#define _Out_writes_bytes_(n)
#define _Printf_format_string_
#define __cdecl
#define FORCEINLINE static inline
#define PAGE_SIZE 4096UL
#define PAGE_SHIFT 12
#define TRUE 1
#define FALSE 0
#define MAXUSHORT UINT16_MAX
#define MAXULONG UINT32_MAX
#define MAXULONGLONG UINT64_MAX
#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); exit(1); } } while (0)
#define ASSERT(expr) CHECK(expr)
#define C_ASSERT(expr) _Static_assert(expr, #expr)
#define PAGED_CODE() ((void)0)
#define FIELD_OFFSET(type, member) ((ULONG)offsetof(type, member))
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof((a)[0]))
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlFillMemory(p, n, v) memset(p, v, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define NT_SUCCESS(status) ((status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_TIMEOUT 0x102
#define STATUS_PENDING 0x103
#define STATUS_DEVICE_BUSY ((NTSTATUS)0x80000011)
#define STATUS_UNSUCCESSFUL ((NTSTATUS)0xC0000001)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000D)
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023)
#define STATUS_DATA_ERROR ((NTSTATUS)0xC000003E)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_DEVICE_NOT_READY ((NTSTATUS)0xC00000A3)
#define STATUS_IO_TIMEOUT ((NTSTATUS)0xC00000B5)
#define STATUS_NOT_SUPPORTED ((NTSTATUS)0xC00000BB)
#define STATUS_INVALID_ADDRESS ((NTSTATUS)0xC0000141)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184)
#define NonPagedPoolNx 0
#define KernelMode 0
#define Executive 0

typedef void VOID, *PVOID, *HANDLE;
typedef char CHAR;
typedef const char *PCSTR;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN, *PBOOLEAN, KIRQL, *PKIRQL;
typedef uint16_t USHORT, *PUSHORT, WCHAR;
typedef const WCHAR *PCWSTR;
typedef int32_t LONG, *PLONG, INT, NTSTATUS;
typedef uint32_t ULONG, *PULONG, UINT, UINT32;
typedef int64_t LONGLONG, LONG64;
typedef uint64_t ULONGLONG, *PULONGLONG, UINT64;
typedef size_t SIZE_T, ULONG_PTR;
typedef float FLOAT;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER, *PLARGE_INTEGER, PHYSICAL_ADDRESS;
typedef int KMUTEX, KSPIN_LOCK, KDPC, KTIMER, KEVENT;
typedef struct { int Unused; } MDL, *PMDL;

#define KeInitializeMutex(mutex, level) ((void)(mutex))
#define KeWaitForSingleObject(...) STATUS_SUCCESS
#define KeReleaseMutex(...) ((void)0)
#define KeMemoryBarrier() ((void)0)
#define KeInvalidateRangeAllCaches(...) ((void)0)
#define KeDelayExecutionThread(...) STATUS_SUCCESS
#define ExAllocatePoolWithTag(type, bytes, tag) malloc(bytes)
#define ExFreePoolWithTag(block, tag) free(block)
#define InterlockedExchange(target, value) __sync_lock_test_and_set(target, value)
#define InterlockedIncrement64(target) __sync_add_and_fetch(target, 1)
#define InterlockedCompareExchange(target, value, comparand) \
    __sync_val_compare_and_swap(target, comparand, value)
#define InterlockedCompareExchange64 InterlockedCompareExchange

static LARGE_INTEGER KeQueryPerformanceCounter(PLARGE_INTEGER Frequency)
{
    static LONGLONG Ticks;
    if (Frequency)
        Frequency->QuadPart = 1000000;
    return (LARGE_INTEGER){++Ticks};
}

static SIZE_T RtlCompareMemory(const void *A, const void *B, SIZE_T Bytes)
{
    SIZE_T i = 0;
    while (i < Bytes && ((const UCHAR *)A)[i] == ((const UCHAR *)B)[i])
        ++i;
    return i;
}

/* The whole driver file, so that no size or limit comes from a copy. */
#include "ps4_gfx3d.c"
/* PS4_WDDM_GFX_IB_SLOT_SIZE, extracted from ps4_wddm_dma.h. */
#include "wddm-slot-size.h"

/* ------------------------------------------------------------ hardware -- */

static struct
{
    ULONGLONG Mc;
    PUCHAR Cpu;
    ULONGLONG Bytes;
} Blocks[64];
static ULONG BlockCount, Submits, MaxDwords;
/* Register values at the last draw, and the index field of the packets that set them. */
static ULONG Registers[0x10000], RegisterIndex[0x10000], Shadow[0x10000], ShadowIndex[0x10000];
static ULONG DrawVertices, LsWrites[32], LsWriteCount;
static ULONGLONG NextMc = 0xF00000000ULL;
/* Writes what the shaders of a probe should, before the draw completes. */
static VOID (*Shade)(ULONG Submit);

static NTSTATUS Allocate(ULONGLONG Size, ULONGLONG Alignment, PPS4_GPU_ALLOC Alloc)
{
    /* Unmapped space behind each block, and poison instead of zeroes. */
    CHECK(BlockCount < RTL_NUMBER_OF(Blocks));
    NextMc = (NextMc + Alignment - 1) & ~(Alignment - 1);
    memset(Alloc, 0, sizeof(*Alloc));
    Alloc->Size = Size;
    Alloc->GpuMcAddr = Blocks[BlockCount].Mc = NextMc;
    Alloc->CpuVa = Blocks[BlockCount].Cpu = aligned_alloc(4096, (Size + 4095) & ~4095ULL);
    CHECK(Alloc->CpuVa != NULL);
    memset(Alloc->CpuVa, 0xCC, Size);
    Blocks[BlockCount++].Bytes = Size;
    NextMc += Size + 65536;
    return STATUS_SUCCESS;
}

static PVOID FromMc(ULONGLONG Mc, ULONGLONG Bytes)
{
    ULONG i;
    for (i = 0; i < BlockCount; ++i)
        if (Mc >= Blocks[i].Mc && Mc - Blocks[i].Mc <= Blocks[i].Bytes &&
            Bytes <= Blocks[i].Bytes - (Mc - Blocks[i].Mc))
            return Blocks[i].Cpu + (Mc - Blocks[i].Mc);
    fprintf(stderr, "GPU address %llx is not allocated\n", (unsigned long long)Mc);
    exit(1);
}

NTSTATUS Ps4Gmc7VramAlloc(PPS4_GMC7_STATE Gmc, ULONGLONG Size, ULONGLONG Alignment, BOOLEAN MapCpuVa,
                          PPS4_GPU_ALLOC Alloc)
{
    return Allocate(Size, Alignment, Alloc);
}
NTSTATUS Ps4Gmc7GttAlloc(PPS4_GMC7_STATE Gmc, ULONGLONG Size, BOOLEAN ZeroInit, PPS4_GPU_ALLOC Alloc)
{
    return Allocate(Size, 4096, Alloc);
}
VOID Ps4Gmc7VramFree(PPS4_GMC7_STATE Gmc, PPS4_GPU_ALLOC Alloc) { memset(Alloc, 0, sizeof(*Alloc)); }
VOID Ps4Gmc7GttFree(PPS4_GMC7_STATE Gmc, PPS4_GPU_ALLOC Alloc) { memset(Alloc, 0, sizeof(*Alloc)); }
VOID Ps4Gmc7FlushHdp(PPS4_GMC7_STATE Gmc) { }
VOID Ps4GpuLog(PS4_GPU_LOG_LEVEL Level, PCSTR Format, ...) { }

/* Walks every packet: a truncated or misaligned stream must not reach the GPU.
 * Occlusion snapshots count one sample per draw. */
NTSTATUS Ps4Gfx7SubmitIb(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute, ULONGLONG IbMc, ULONG Dwords, ULONG Vmid,
                         PULONGLONG Fence)
{
    const ULONG *Ib = FromMc(IbMc, Dwords * sizeof(ULONG));
    ULONG Pos = 0, Samples = 0;

    LsWriteCount = 0;
    while (Pos < Dwords)
    {
        const ULONG Header = Ib[Pos], Count = ((Header >> 16) & 0x3FFF) + 1, Op = (Header >> 8) & 0xFF;

        CHECK((Header >> 30) == 3 && Count < Dwords - Pos);
        if (Op == PM4_SET_CONTEXT_REG || Op == PM4_SET_SH_REG || Op == PM4_SET_UCONFIG_REG)
        {
            const ULONG Base = Op == PM4_SET_CONTEXT_REG ? PM4_SET_CONTEXT_REG_START :
                               Op == PM4_SET_SH_REG ? PM4_SET_SH_REG_START : PM4_SET_UCONFIG_REG_START;
            ULONG i;

            for (i = 0; i + 1 < Count; ++i)
            {
                const ULONG Register = Base + (Ib[Pos + 1] & 0xFFFF) + i;

                Shadow[Register] = Ib[Pos + 2 + i];
                ShadowIndex[Register] = Ib[Pos + 1] >> 28;
                if (Register >= PS4_GFX7_REG_PGM_LO_LS && Register <= PS4_GFX7_REG_PGM_RSRC2_LS &&
                    LsWriteCount < RTL_NUMBER_OF(LsWrites))
                    LsWrites[LsWriteCount++] = Register;
            }
        }
        if (Op == PM4_DRAW_INDEX_AUTO)
        {
            ++Samples;
            DrawVertices = Ib[Pos + 1];
            memcpy(Registers, Shadow, sizeof(Registers));
            memcpy(RegisterIndex, ShadowIndex, sizeof(RegisterIndex));
        }
        else if (Op == PM4_EVENT_WRITE && (Ib[Pos + 1] & 0x3F) == PM4_EVENT_ZPASS_DONE)
        {
            ULONGLONG Mc = Ib[Pos + 2] | ((ULONGLONG)(Ib[Pos + 3] & 0xFFFF) << 32);
            *(PULONGLONG)FromMc(Mc, sizeof(ULONGLONG)) = PS4_3D_OCCLUSION_VALID | Samples;
        }
        Pos += Count + 1;
    }
    if (Shade)
        Shade(Submits);
    if (Dwords > MaxDwords)
        MaxDwords = Dwords;
    *Fence = ++Submits;
    return STATUS_SUCCESS;
}
NTSTATUS Ps4Gfx7WaitFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute, ULONGLONG Fence, ULONG TimeoutMs)
{
    return STATUS_SUCCESS;
}
NTSTATUS Ps4Gfx7SubmitIbNonBlocking(PPS4_GFX7_STATE Gfx, ULONGLONG IbMc, ULONG Dwords, PULONGLONG Fence)
{
    return Ps4Gfx7SubmitIb(Gfx, FALSE, IbMc, Dwords, 0, Fence);
}

ULONGLONG Ps4Gfx7QueryCompletedFence(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute)
{
    return Submits;
}

/* --------------------------------------------------------------- cases -- */

static PS4_GMC7_STATE Gmc;
static PS4_GFX7_STATE Gfx;
static PS4_GFX3D_STATE Gfx3d;

static VOID Report(const char *Name)
{
    printf("%s: %u submits, up to %u dwords\n", Name, Submits, MaxDwords);
    Submits = MaxDwords = 0;
}

/* The boot probes failed with STATUS_BUFFER_TOO_SMALL before their first
 * submission, because their slot had room for only 384 DWORDs of commands. */
static VOID TestAdvancedRaster(VOID)
{
    CHECK(Ps4Gfx3dProbeAdvancedRaster(&Gfx3d) == STATUS_SUCCESS);
    CHECK(Submits == 1 && Gfx3d.PointGsProbeBo.Size != 0);
    Report("point GS probe");
}

static VOID ShadeGeometryGs(ULONG Submit)
{
    PS4_GS_PROBE_LAYOUT Layout;
    PULONG Pixels;
    ULONG i, Pixel;

    CHECK(Ps4GsProbeLayout(&Layout) && Submit < RTL_NUMBER_OF(Ps4GsProbeCases));
    Pixels = (PULONG)((PUCHAR)Gfx3d.GeometryGsProbeBo.CpuVa + Layout.Targets);
    for (i = 0; i < 2 * PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++i)
    {
        Pixel = i % (PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG)) / 4;
        Pixels[i] = Ps4GsProbeExpected(&Ps4GsProbeCases[Submit], i / (PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG)),
                                       Pixel % PS4_GS_PROBE_WIDTH, Pixel / PS4_GS_PROBE_WIDTH, i % 4);
    }
}

/* Every case has to reach the GPU, not only the first one. */
static VOID TestGeometryGs(VOID)
{
    Gfx3d.PointGsProbePassed = TRUE;
    Shade = ShadeGeometryGs;
    CHECK(Ps4Gfx3dProbeGeometryGs(&Gfx3d) == STATUS_SUCCESS);
    Shade = NULL;
    CHECK(Submits == RTL_NUMBER_OF(Ps4GsProbeCases) && Gfx3d.GeometryGsProbePassed);
    Report("geometry GS probe");
}

static VOID ShadeGeometrySo(ULONG Submit)
{
    const PS4_GS_SO_PROBE_CASE *Case = &Ps4GsSoProbeCases[Submit];
    PS4_GS_SO_PROBE_LAYOUT Layout;
    PS4_3D_SO_STATS_RESULT *Result;
    PULONG Data, Pixels;
    ULONGLONG Written, Needed;
    ULONG i, k;

    CHECK(Submit < RTL_NUMBER_OF(Ps4GsSoProbeCases) && Ps4GsSoProbeLayout(&Layout));
    Data = (PULONG)((PUCHAR)Gfx3d.GsSoProbeBo.CpuVa + Layout.Data);
    Pixels = (PULONG)((PUCHAR)Gfx3d.GsSoProbeBo.CpuVa + Layout.Target);
    Result = (PS4_3D_SO_STATS_RESULT *)(Data + PS4_GS_SO_PROBE_STATS);
    for (i = 0; i < 4; ++i)
    {
        Data[PS4_GS_SO_PROBE_CURSORS + i] = Ps4GsSoProbeCursor(Case, i);
        for (k = 0; k < PS4_GS_SO_PROBE_REGION_DWORDS; ++k)
            Data[i * PS4_GS_SO_PROBE_REGION_DWORDS + k] = Ps4GsSoProbeExpected(Case, i, k);
        if (!Ps4GsSoProbeStatistics(Submit, i, &Written, &Needed))
            continue;
        Result->Counters[0][i][0] = Result->Counters[0][i][1] = PS4_3D_SO_STATS_VALID;
        Result->Counters[1][i][0] = PS4_3D_SO_STATS_VALID | Needed;
        Result->Counters[1][i][1] = PS4_3D_SO_STATS_VALID | Written;
    }
    for (i = 0; i < PS4_GS_PROBE_TARGET_BYTES / sizeof(ULONG); ++i)
        Pixels[i] = Ps4GsSoProbePixel(Case, i / 4 % PS4_GS_PROBE_WIDTH, i / 4 / PS4_GS_PROBE_WIDTH, i % 4);
}

static VOID TestGeometrySo(VOID)
{
    Gfx3d.CompiledVsSoProbePassed = Gfx3d.MultiSlotSoProbePassed = TRUE;
    Shade = ShadeGeometrySo;
    CHECK(Ps4Gfx3dProbeGeometryStreamOutput(&Gfx3d, TRUE) == STATUS_SUCCESS);
    Shade = NULL;
    CHECK(Submits == RTL_NUMBER_OF(Ps4GsSoProbeCases) && Gfx3d.GsSoProbePassed && Gfx3d.SoStatsProbePassed);
    Report("geometry stream-output probe");
}

/* The register writes of a tessellation draw, by D3D11 token and by layout. */
static VOID CheckTessState(const PS4_WDDM_3D_CMD *Cmd, const PS4_WDDM_3D_ADDRS *Addrs, ULONG Patches)
{
    const PS4_3D_TESS_DRAW *Tess = &Cmd->Tess;
    const ULONG Domain = Tess->Config & 15, Partitioning = Tess->Config >> 4 & 15, Topology = Tess->Config >> 8 & 15;
    const ULONG InputPoints = Tess->Config >> 12 & 63, OutputPoints = Tess->Config >> 18 & 63;
    const ULONGLONG FactorMc = Addrs->TessRing + 254 * 32768;
    const BOOLEAN DsId = ((Tess->Ds.PgmRsrc1 >> 24) & 3) == 3;
    const ULONG *Hs = &Registers[0x2D0C], *Ds = &Registers[0x2C4C];
    const ULONG Offchip = (ULONG)Addrs->TessRing;

    CHECK(Registers[0xA2D5] == (1 | 1 << 2 | 1 << 6 | 1 << 8)); /* LS, HS, DS as VS, dynamic HS */
    CHECK(Registers[0xA2D6] == (Patches | InputPoints << 8 | OutputPoints << 14));
    CHECK(RegisterIndex[0xA2D6] == 2);
    CHECK(Registers[0xA2DB] == (Domain - 1 | (Partitioning - 1) << 2 | (Topology - 1) << 5));
    CHECK(Registers[0xA2AA] == (Patches - 1 | 1 << 20 | (Tess->Flags & 1 ? 3 << 18 : 0)));
    CHECK(RegisterIndex[0xA2AA] == 1);
    CHECK(Registers[0xA290] == DsId && Registers[0xA2A1] == DsId); /* Scenario A, primitive ID. */
    CHECK(Registers[0xC242] == 9 && RegisterIndex[0xC242] == 1);
    CHECK(Registers[0xC24E] == 0x6000 && Registers[0xC24F] == 254 && Registers[0xC250] == (ULONG)(FactorMc >> 8));

    CHECK(Registers[0x2D48] == (ULONG)(Addrs->VsCode >> 8) && Registers[0x2D47] == 0xFFFF);
    CHECK(Registers[0x2D4B] == (Cmd->Vs.PgmRsrc2 | (Patches * Tess->LdsBytesPerPatch + 511) / 512 << 7)); /* LDS_SIZE [15:7] */
    CHECK((Registers[0x2D4B] >> 7 & 0x1FF) * 512 >= Patches * Tess->LdsBytesPerPatch && !(Registers[0x2D4B] >> 16));
    /* CIK needs RSRC2_LS twice, with another LS register in between. */
    CHECK(LsWriteCount >= 3 && LsWrites[LsWriteCount - 1] == 0x2D4B && LsWrites[LsWriteCount - 2] == 0x2D4A &&
          LsWrites[LsWriteCount - 3] == 0x2D4B);
    CHECK(Registers[0x2D08] == (ULONG)(Addrs->TessHsCode >> 8) && Registers[0x2D0A] == Tess->Hs.PgmRsrc1 &&
          Registers[0x2D0B] == Tess->Hs.PgmRsrc2 && Registers[0x2D07] == 0);
    CHECK(Registers[0x2C48] == (ULONG)(Addrs->TessDsCode >> 8) && Registers[0x2C4A] == Tess->Ds.PgmRsrc1 &&
          Registers[0x2C4B] == Tess->Ds.PgmRsrc2);
    /* Raw buffers without a stride or swizzle, readable and writable as DWORDs. */
    CHECK(Hs[6] == Offchip && Hs[7] == (ULONG)(Addrs->TessRing >> 32) && Hs[8] == 254 * 32768);
    CHECK(Hs[10] == (ULONG)FactorMc && Hs[11] == (ULONG)(FactorMc >> 32) && Hs[12] == 0x18000 && Hs[14] == Patches);
    CHECK(Ds[6] == Offchip && Ds[7] == Hs[7] && Ds[8] == Hs[8] && Ds[9] == Hs[9] && Ds[10] == Patches);
}

static ULONG TessCorruptWord; /* 1 + index of the target DWORD that the GPU gets wrong. */

static VOID ShadeTessellation(ULONG Submit)
{
    static const ULONG Groups[] = {16, 16, 16, 16, 16, 1, 16};
    const PS4_TESS_PROBE_CASE *Case = &Ps4TessProbeCases[Submit];
    const PS4_TESS_PROBE_PIPELINE *Pipeline = &Ps4TessProbePipelines[Case->Pipeline];
    PS4_TESS_PROBE_LAYOUT Layout;
    PS4_GS_PROBE_WORK *Work = calloc(1, sizeof(*Work));
    PULONG Target;
    ULONG X, Y, i;

    Ps4TessProbeLayout(&Layout);
    if (Submit == RTL_NUMBER_OF(Ps4TessProbeCases))
    {
        /* The register dump: the quad fill draw with another DS, and room for its records. */
        CHECK(TessCorruptWord && DrawVertices == 160 && Registers[0x2C4A] == 0x032C00C2 && Registers[0x2C4B] == 0xA0);
        CHECK(Registers[0xA290] == 1 && Registers[0xA2A1] == 1); /* v3 is the primitive ID. */
        CHECK(!memcmp(FromMc((ULONGLONG)Registers[0x2C48] << 8, sizeof(Ps4TessProbeDumpDsCode)),
                      Ps4TessProbeDumpDsCode, sizeof(Ps4TessProbeDumpDsCode)));
        CHECK(PS4_TESS_PROBE_DUMP_OFFSET == Ps4TessProbeDumpDsCode[4] && sizeof(PS4_TESS_PROBE_DUMP) == 32);
        free(Work);
        return;
    }
    CHECK(Work && Submit < RTL_NUMBER_OF(Ps4TessProbeCases) && RTL_NUMBER_OF(Groups) == RTL_NUMBER_OF(Ps4TessProbeCases));
    CHECK(Ps4TessProbeRecord(Case, &Layout, Gfx3d.TessProbeBo.GpuMcAddr, Work));
    CHECK(DrawVertices == Case->Patches * Pipeline->InputPoints);
    CheckTessState(&Work->Cmd, &Work->Addrs, Groups[Submit]);
    CHECK(Work->Cmd.Vs.PgmRsrc2 == Pipeline->Stages[0].Rsrc2);
    /* The programs are where the registers point. */
    for (i = 0; i < 3; ++i)
        CHECK(!memcmp(FromMc(i == 0 ? Work->Addrs.VsCode : i == 1 ? Work->Addrs.TessHsCode : Work->Addrs.TessDsCode,
                             Pipeline->Stages[i].Bytes), Pipeline->Stages[i].Code, Pipeline->Stages[i].Bytes));
    CHECK(!memcmp(FromMc(Work->Addrs.PsCode, Ps4TessProbePs.Bytes), Ps4TessProbePs.Code, Ps4TessProbePs.Bytes));
    Target = FromMc(Work->Addrs.Rtv, PS4_TESS_PROBE_TARGET_BYTES);
    for (Y = 0; Y < PS4_TESS_PROBE_ROWS; ++Y)
        for (X = 0; X < PS4_TESS_PROBE_PITCH; ++X)
            Ps4TessProbeExpected(Case, X, Y, Target + (Y * PS4_TESS_PROBE_PITCH + X) * 4);
    if (TessCorruptWord)
        Target[TessCorruptWord - 1] ^= 1;
    free(Work);
}

static VOID TestTessellation(VOID)
{
    ULONG i;

    CHECK(Ps4Gfx7PlanTessPatches(3, 3, 48, 64) == 16 && Ps4Gfx7PlanTessPatches(1, 1, 16, 16) == 16);
    CHECK(Ps4Gfx7PlanTessPatches(32, 32, 32768, 32768) == 1 && Ps4Gfx7PlanTessPatches(32, 32, 0, 0) == 8);
    CHECK(Ps4Gfx7PlanTessPatches(4, 4, 2048, 80) == 8 && Ps4Gfx7PlanTessPatches(4, 4, 64, 4096) == 8);
    CHECK(Ps4Gfx7PlanTessPatches(5, 5, 80, 80) == 12); /* 80 lanes would leave most of a wave empty. */
    CHECK(!Ps4Gfx7PlanTessPatches(0, 3, 0, 0) && !Ps4Gfx7PlanTessPatches(3, 0, 0, 0));
    CHECK(!Ps4Gfx7PlanTessPatches(33, 3, 0, 0) && !Ps4Gfx7PlanTessPatches(3, 33, 0, 0));
    CHECK(!Ps4Gfx7PlanTessPatches(3, 3, 32769, 0) && !Ps4Gfx7PlanTessPatches(3, 3, 0, 32769));
    CHECK(Ps4Gfx7TessLdsUnits(1, 28672) == 56 && Ps4Gfx7TessLdsUnits(3, 171) == 2 && !Ps4Gfx7TessLdsUnits(16, 0));
    for (i = 0; i < 6 * 6 * 6; ++i)
    {
        const ULONG Domain = i / 36, Partitioning = i / 6 % 6, Topology = i % 6;
        CHECK(Ps4Gfx7TessConfigValid(Domain, Partitioning, Topology) ==
              (Domain >= 1 && Domain <= 3 && Partitioning >= 1 && Partitioning <= 4 &&
               (Topology == 1 || (Domain == 1 ? Topology == 2 : Topology == 3 || Topology == 4))));
    }

    Shade = ShadeTessellation;
    CHECK(Ps4Gfx3dProbeTessellation(&Gfx3d) == STATUS_SUCCESS);
    CHECK(Submits == RTL_NUMBER_OF(Ps4TessProbeCases) && Gfx3d.TessProbePassed);
    Report("tessellation probe");
    /* The rings stay allocated, so a second run is refused. A wrong guard DWORD fails every
     * case, but all of them still run, and then the register dump. */
    CHECK(Ps4Gfx3dProbeTessellation(&Gfx3d) == STATUS_INVALID_DEVICE_STATE && !Gfx3d.TessProbePassed);
    Ps4Gmc7VramFree(&Gmc, &Gfx3d.TessProbeBo);
    TessCorruptWord = PS4_TESS_PROBE_TARGET_BYTES / sizeof(ULONG);
    CHECK(Ps4Gfx3dProbeTessellation(&Gfx3d) == STATUS_DATA_ERROR);
    CHECK(Submits == RTL_NUMBER_OF(Ps4TessProbeCases) + 1 && !Gfx3d.TessProbePassed);
    TessCorruptWord = 0;
    Shade = NULL;
    Submits = MaxDwords = 0;
}

/* A geometry draw with nearly every optional state in the slot of a WDDM draw. */
static VOID TestLargestGeometryDraw(VOID)
{
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static PS4_WDDM_3D_MRT Mrt;
    PS4_GPU_ALLOC Slot, Target;
    PS4_3D_POINT_GS_DRAW *Geometry = &Cmd.PointGs;
    ULONG EsGsBytes, GsVsBytes, i, Dwords;
    ULONGLONG IbMc, Fence;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(4UL << 20, 4096, &Target) == STATUS_SUCCESS);
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT | PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL |
                  PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES | PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS |
                  PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS | PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE | PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDIRECT |
                    PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE | PS4_3D_DRAW_STENCIL_ENABLE |
                    PS4_3D_DRAW_BLEND_ENABLE | PS4_3D_DRAW_OCCLUSION;
    Cmd.Topology = PS4_3D_TOPO_TRILIST;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.ColorWriteMask = 0xF;
    Cmd.Blend = (PS4_3D_BLEND_DESC){PS4_3D_BLEND_ONE, PS4_3D_BLEND_ONE, PS4_3D_BLEND_OP_ADD,
                                    PS4_3D_BLEND_ONE, PS4_3D_BLEND_ONE, PS4_3D_BLEND_OP_ADD};
    Cmd.FrontStencil = Cmd.BackStencil = (PS4_3D_STENCIL_FACE){
        PS4_3D_CMP_ALWAYS, PS4_3D_STENCIL_OP_KEEP, PS4_3D_STENCIL_OP_KEEP, PS4_3D_STENCIL_OP_KEEP};
    Cmd.DepthFunc = PS4_3D_CMP_ALWAYS;
    Cmd.DepthBias.Slope = 1.0f;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = Cmd.DsvWidth = Cmd.DsvHeight = 64;
    Cmd.RtvPitchBytes = Cmd.DsvPitchBytes = 256;
    Cmd.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ScissorRight = Cmd.ScissorBottom = 64;
    Cmd.IndirectBufferByteSize = 20;
    Cmd.IndexBufferByteSize = 4096;
    Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = Geometry->Gs.CodeSizeBytes = Geometry->GsCopyVs.CodeSizeBytes = 4;
    Cmd.Vs.VsDistanceMasks = 0x0F;
    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = PS4_3D_MAX_INTERP_PARAMS;
    Cmd.Ps.PsInputEna = 2;
    for (i = 0; i < PS4_3D_MAX_INTERP_PARAMS; ++i)
        Cmd.Ps.PsInputCntl[i] = i;
    Geometry->EsItemDwords = Geometry->GsVertexDwords = 4;
    Geometry->MaxVertices = Geometry->InputVertices = 3;
    Geometry->OutputPrimitive = 2;
    Geometry->Instances = 2;
    Geometry->OutputFlags = PS4_3D_GS_WRITES_VIEWPORT;
    CHECK(Ps4WddmGeometryGsRingSizes(3, 4, 4, 3, &EsGsBytes, &GsVsBytes, &Geometry->RingBytes));
    for (i = 1; i < PS4_3D_MAX_VIEWPORTS; ++i)
    {
        Cmd.ExtraViewports[i - 1] = (PS4_3D_VIEWPORT){(float)i, 0.0f, 32.0f, 32.0f, 0.0f, 1.0f};
        Ps4WddmSetGsScissor(&Cmd, i, 0, 0, 64, 64);
    }

    Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr;
    Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x100;
    Geometry->Gs.CodeAddress = Addrs.GsCode = Target.GpuMcAddr + 0x200;
    Geometry->GsCopyVs.CodeAddress = Addrs.GsCopyVsCode = Target.GpuMcAddr + 0x300;
    Addrs.Src = Target.GpuMcAddr + 0x1000;
    Addrs.Dst = Target.GpuMcAddr + 0x2000;
    Addrs.Predicate = Target.GpuMcAddr + 0x3000;
    Addrs.Indirect = Target.GpuMcAddr + 0x3100;
    Addrs.Ib = Target.GpuMcAddr + 0x4000;
    Geometry->RingAddress = Addrs.PointGsRing = Target.GpuMcAddr + 0x100000;
    Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0x10000;
    Cmd.DsvAddress = Addrs.Dsv = Target.GpuMcAddr + 0x20000;
    Addrs.Mrt = &Mrt;
    Mrt.ExportMask = Cmd.GsMrt.Mrt.ExportMask = 0xFF;
    for (i = 0; i < RTL_NUMBER_OF(Mrt.Rtvs); ++i)
    {
        Mrt.Rtvs[i] = (PS4GPU_MRT_TARGET){Addrs.Rtv + 0x10000ULL * (i + 2), PS4_3D_FMT_R8G8B8A8_UNORM,
                                          64, 64, 256, 0xF, TRUE};
        Cmd.GsMrt.Mrt.Rtvs[i].Blend = Cmd.Blend;
    }
    CHECK(Ps4WddmValidPointGsDraw(&Cmd));
    CHECK(Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, &Cmd, &Addrs, TRUE, Slot.CpuVa, Slot.GpuMcAddr,
                                 PS4_WDDM_GFX_IB_SLOT_SIZE, &IbMc, &Dwords) == STATUS_SUCCESS);
    CHECK(Ps4Gfx7SubmitIb(&Gfx, FALSE, IbMc, Dwords, 0, &Fence) == STATUS_SUCCESS);
    /* Leave room for the state that this draw does not have. */
    CHECK(IbMc + (Dwords + 256) * sizeof(ULONG) <= Slot.GpuMcAddr + Slot.Size);
    Report("largest geometry draw");
}

/* A record in the slot of a WDDM draw, with the state of the draw in Registers. */
static NTSTATUS BuildDraw(const PS4_WDDM_3D_CMD *Cmd, const PS4_WDDM_3D_ADDRS *Addrs, const PS4_GPU_ALLOC *Slot)
{
    ULONGLONG IbMc, Fence;
    ULONG Dwords;
    NTSTATUS Status = Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, Cmd, Addrs, TRUE, Slot->CpuVa, Slot->GpuMcAddr,
                                             PS4_WDDM_GFX_IB_SLOT_SIZE, &IbMc, &Dwords);
    if (Status != STATUS_SUCCESS)
        return Status;
    CHECK(Ps4Gfx7SubmitIb(&Gfx, FALSE, IbMc, Dwords, 0, &Fence) == STATUS_SUCCESS);
    CHECK(IbMc + (Dwords + 256) * sizeof(ULONG) <= Slot->GpuMcAddr + Slot->Size);
    return STATUS_SUCCESS;
}

static VOID TestTessellationDraws(VOID)
{
    static PS4_WDDM_3D_CMD Cmd, Plain;
    static PS4_WDDM_3D_ADDRS Addrs;
    PS4_GPU_ALLOC Slot, Target;
    ULONG i;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(16UL << 20, 4096, &Target) == STATUS_SUCCESS);
    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION_TESS | PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL |
                  PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES | PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS |
                  PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS | PS4_WDDM_3D_CMD_VERSION_PREDICATE |
                  PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP | PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE | PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE |
                    PS4_3D_DRAW_STENCIL_ENABLE | PS4_3D_DRAW_BLEND_ENABLE | PS4_3D_DRAW_OCCLUSION;
    Cmd.Topology = PS4_3D_TOPO_PATCHLIST;
    Cmd.VertexOrIndexCount = 160;
    Cmd.InstanceCount = 1;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.ColorWriteMask = 0xF;
    Cmd.Blend = (PS4_3D_BLEND_DESC){PS4_3D_BLEND_ONE, PS4_3D_BLEND_ONE, PS4_3D_BLEND_OP_ADD,
                                    PS4_3D_BLEND_ONE, PS4_3D_BLEND_ONE, PS4_3D_BLEND_OP_ADD};
    Cmd.FrontStencil = Cmd.BackStencil = (PS4_3D_STENCIL_FACE){
        PS4_3D_CMP_ALWAYS, PS4_3D_STENCIL_OP_KEEP, PS4_3D_STENCIL_OP_KEEP, PS4_3D_STENCIL_OP_KEEP};
    Cmd.DepthFunc = PS4_3D_CMP_ALWAYS;
    Cmd.DepthBias.Slope = 1.0f;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = Cmd.DsvWidth = Cmd.DsvHeight = 64;
    Cmd.RtvPitchBytes = Cmd.DsvPitchBytes = 256;
    Cmd.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ScissorRight = Cmd.ScissorBottom = 64;
    Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = Cmd.Tess.Hs.CodeSizeBytes = Cmd.Tess.Ds.CodeSizeBytes = 4;
    Cmd.Vs.VsDistanceMasks = 0x0F;
    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = PS4_3D_MAX_WIDE_INTERP_PARAMS;
    Cmd.Ps.PsInputEna = 2;
    Cmd.Vs.PgmRsrc2 = 0x20;
    Cmd.Tess.Hs.PgmRsrc2 = Cmd.Tess.Ds.PgmRsrc2 = 0xA0;
    Cmd.Tess.Ds.PgmRsrc1 = 3UL << 24;
    Cmd.Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Cmd.Tess.Config = Ps4WddmTessConfig(3, 1, 4, 32, 32);
    Cmd.Tess.LdsBytesPerPatch = Cmd.Tess.OffchipBytesPerPatch = 32768;
    Cmd.Tess.Flags = PS4_3D_TESS_USES_PRIMITIVE_ID;

    Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr;
    Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x100;
    Cmd.Tess.Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x200;
    Cmd.Tess.Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0x300;
    Cmd.Tess.RingAddress = Addrs.TessRing = Target.GpuMcAddr + 0x100100;
    Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0x10000;
    Cmd.DsvAddress = Addrs.Dsv = Target.GpuMcAddr + 0x20000;
    Addrs.Src = Target.GpuMcAddr + 0x1000;
    Addrs.Dst = Target.GpuMcAddr + 0x2000;
    Addrs.Predicate = Target.GpuMcAddr + 0x3000;

    /* The path stays closed until the probe has passed. */
    Gfx3d.TessProbePassed = FALSE;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_NOT_SUPPORTED);
    Gfx3d.TessProbePassed = TRUE;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && DrawVertices == 160);
    CheckTessState(&Cmd, &Addrs, 1);
    CHECK(Registers[0x2D4C] == (ULONG)Slot.GpuMcAddr); /* The LS reads the VS table. */
    Report("largest tessellation draw");

    /* Points are one pixel wide and turn clip distances into cull distances. */
    Cmd.Tess.Config = Ps4WddmTessConfig(2, 3, 1, 1, 32);
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER); /* Depth bias is for triangles. */
    Cmd.Version &= ~PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS;
    Shadow[0xA280] = Shadow[mmPA_SU_LINE_CNTL] = 0;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CheckTessState(&Cmd, &Addrs, 1);
    CHECK(Registers[0xA280] == 0x80008 && !Registers[mmPA_SU_LINE_CNTL]);
    CHECK((Registers[mmPA_CL_VS_OUT_CNTL] & 0xFFFF) == 0x0F00);
    Cmd.Tess.Config = Ps4WddmTessConfig(1, 4, 2, 2, 1);
    Shadow[0xA280] = Shadow[mmPA_SU_LINE_CNTL] = 0;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CheckTessState(&Cmd, &Addrs, 1);
    CHECK(!Registers[0xA280] && Registers[mmPA_SU_LINE_CNTL] == CIK_LINE_WIDTH_ONE_PIXEL);
    CHECK((Registers[mmPA_CL_VS_OUT_CNTL] & 0xFFFF) == 0x000F);

    /* The next draw leaves nothing of the tessellation state behind. */
    Plain = Cmd;
    memset(&Plain.Tess, 0, sizeof(Plain.Tess));
    Plain.Version = PS4_WDDM_3D_CMD_VERSION;
    Plain.Topology = PS4_3D_TOPO_TRILIST;
    Plain.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
    Plain.VertexOrIndexCount = 3;
    Plain.Vs.ParamCount = Plain.Ps.ParamCount = 1;
    CHECK(BuildDraw(&Plain, &Addrs, &Slot) == STATUS_SUCCESS);
    CHECK(!Registers[0xA2D5] && !Registers[0xA290] && !Registers[0xA2A1] && Registers[0xA2AA] == 0xFF);
    CHECK(Registers[0xC242] == CIK_DI_PT_TRILIST && Registers[0x2C48] == (ULONG)(Addrs.VsCode >> 8));
    /* Only a tessellation record can draw patches. */
    Plain.Topology = PS4_3D_TOPO_PATCHLIST;
    CHECK(BuildDraw(&Plain, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);

    for (i = 0; i < 6; ++i)
    {
        PS4_WDDM_3D_ADDRS Bad = Addrs;
        ULONGLONG *const Fields[] = {&Bad.VsCode, &Bad.TessHsCode, &Bad.TessDsCode, &Bad.TessRing};

        if (i < 4)
            *Fields[i] = 0;
        else
            *Fields[i - 3] += 0x80;
        CHECK(BuildDraw(&Cmd, &Bad, &Slot) == STATUS_INVALID_PARAMETER);
    }
    Addrs.TessRing += 0x80;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);
    Gfx3d.TessProbePassed = FALSE;
    Submits = MaxDwords = 0;
}

int main(void)
{
    Gmc.Initialized = Gmc.GartReady = Gfx.Initialized = Gfx.GfxRing.Ready = TRUE;
    Gmc.PciDeviceId = PS4GPU_PCI_DEVICE_LIVERPOOL_REFRESH;
    Gfx.Config.NumShaderEngines = 2;
    CHECK(Ps4Gfx3dInit(&Gfx3d, &Gmc, &Gfx, NULL) == STATUS_SUCCESS);
    Submits = MaxDwords = 0;

    TestAdvancedRaster();
    TestGeometryGs();
    TestGeometrySo();
    TestTessellation();
    TestLargestGeometryDraw();
    TestTessellationDraws();
    return 0;
}
