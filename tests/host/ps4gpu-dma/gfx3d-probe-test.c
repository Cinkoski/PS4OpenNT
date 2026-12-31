/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Run the GFX7 probes with the real command builder and slot sizes
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <limits.h>
#include <math.h>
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
#define RtlMoveMemory(d, s, n) memmove(d, s, n)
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
#include "tess-resources-vm.h"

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
/* What the last submission copied with DMA_DATA, and its compute dispatches. */
static ULONG CopiedBytes, Dispatches;
static ULONG DrawVertices, LsWrites[32], LsWriteCount;
/* The last draw packet, with the arguments of an indirect one read from memory. */
static struct
{
    BOOLEAN Indexed, Indirect;
    ULONG Count, Instances, FirstIndex, MaxIndices, IndexBytes;
    ULONGLONG IndexMc;
} LastDraw;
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

/* The command processor puts the offsets of an indirect draw into two persistent-state
 * registers. Without an index, DWORD 2 is the first vertex. */
static VOID LoadIndirectDraw(const ULONG *Packet, ULONGLONG BaseMc, BOOLEAN Indexed)
{
    const ULONG *Arguments = FromMc(BaseMc + Packet[1], Indexed ? 20 : 16);

    CHECK(Packet[4] == (Indexed ? 0 : 2)); /* DI_SRC_SEL_DMA or DI_SRC_SEL_AUTO_INDEX */
    LastDraw.Count = Arguments[0];
    LastDraw.Instances = Arguments[1];
    LastDraw.FirstIndex = Indexed ? Arguments[2] : 0;
    CHECK(Packet[2] <= 0xFFFF && Packet[3] <= 0xFFFF);
    Shadow[PM4_SET_SH_REG_START + Packet[2]] = Arguments[Indexed ? 3 : 2];
    Shadow[PM4_SET_SH_REG_START + Packet[3]] = Arguments[Indexed ? 4 : 3];
}

/* Walks every packet: a truncated or misaligned stream must not reach the GPU.
 * Occlusion snapshots count one sample per draw. */
NTSTATUS Ps4Gfx7SubmitIb(PPS4_GFX7_STATE Gfx, BOOLEAN IsCompute, ULONGLONG IbMc, ULONG Dwords, ULONG Vmid,
                         PULONGLONG Fence)
{
    const ULONG *Ib = FromMc(IbMc, Dwords * sizeof(ULONG));
    ULONG Pos = 0, Samples = 0;
    ULONGLONG IndirectMc = 0;

    LsWriteCount = CopiedBytes = Dispatches = 0;
    memset(&LastDraw, 0, sizeof(LastDraw));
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
        else if (Op == PM4_INDEX_TYPE)
            LastDraw.IndexBytes = Ib[Pos + 1] ? 4 : 2;
        else if (Op == PM4_NUM_INSTANCES)
            LastDraw.Instances = Ib[Pos + 1];
        else if (Op == PM4_INDEX_BASE)
            LastDraw.IndexMc = Ib[Pos + 1] | (ULONGLONG)Ib[Pos + 2] << 32;
        else if (Op == PM4_INDEX_BUFFER_SIZE)
            LastDraw.MaxIndices = Ib[Pos + 1];
        else if (Op == PM4_SET_BASE && Ib[Pos + 1] == 1)
            IndirectMc = Ib[Pos + 2] | (ULONGLONG)Ib[Pos + 3] << 32;
        else if (Op == 0x40) /* COPY_DATA, from memory to a register */
        {
            CHECK((Ib[Pos + 1] & 0xF0F) == 1 && Ib[Pos + 4] < RTL_NUMBER_OF(Shadow) && Ib[Pos + 5] == 0);
            Shadow[Ib[Pos + 4]] = *(const ULONG *)FromMc(Ib[Pos + 2] | (ULONGLONG)Ib[Pos + 3] << 32, 4);
        }
        else if (Op == PM4_DISPATCH_DIRECT)
            ++Dispatches;
        else if (Op == 0x50 && (Ib[Pos + 1] >> 29 & 3) == 2) /* DMA_DATA, a DWORD to memory */
        {
            PULONG Dst = (PULONG)FromMc(Ib[Pos + 4] | (ULONGLONG)Ib[Pos + 5] << 32, Ib[Pos + 6]);
            ULONG i;

            CHECK(Ib[Pos + 6] <= 0x1FFFFF && !(Ib[Pos + 6] & 3));
            for (i = 0; i < Ib[Pos + 6] / 4; ++i)
                Dst[i] = Ib[Pos + 2];
        }
        else if (Op == 0x50) /* DMA_DATA, from memory to memory */
        {
            const ULONG Bytes = Ib[Pos + 6] & 0x1FFFFF;

            memcpy(FromMc(Ib[Pos + 4] | (ULONGLONG)Ib[Pos + 5] << 32, Bytes),
                   FromMc(Ib[Pos + 2] | (ULONGLONG)Ib[Pos + 3] << 32, Bytes), Bytes);
            CopiedBytes += Bytes;
        }
        if (Op == PM4_DRAW_INDEX_AUTO || Op == PM4_DRAW_INDEX_2 || Op == PM4_DRAW_INDIRECT || Op == PM4_DRAW_INDEX_INDIRECT)
        {
            ++Samples;
            LastDraw.Indexed = Op == PM4_DRAW_INDEX_2 || Op == PM4_DRAW_INDEX_INDIRECT;
            LastDraw.Indirect = Op == PM4_DRAW_INDIRECT || Op == PM4_DRAW_INDEX_INDIRECT;
            if (LastDraw.Indirect)
                LoadIndirectDraw(Ib + Pos, IndirectMc, LastDraw.Indexed);
            else if (LastDraw.Indexed)
            {
                LastDraw.MaxIndices = Ib[Pos + 1];
                LastDraw.IndexMc = Ib[Pos + 2] | (ULONGLONG)Ib[Pos + 3] << 32;
                LastDraw.Count = Ib[Pos + 4];
                CHECK(Ib[Pos + 5] == 0); /* DI_SRC_SEL_DMA */
            }
            else if (Ib[Pos + 2] & 1UL << 6) /* USE_OPAQUE: the size that the stream output has written. */
                LastDraw.Count = (Shadow[0xA2CB] - Shadow[0xA2CA]) / Shadow[0xA2CC];
            else
                LastDraw.Count = Ib[Pos + 1];
            DrawVertices = LastDraw.Count;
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
    /* WD_SWITCH_ON_EOP, SWITCH_ON_EOI and PARTIAL_ES_WAVE_ON, PARTIAL_VS_WAVE_ON. */
    CHECK(Registers[0xA2AA] == (Patches - 1 | 1 << 20 | (Tess->Flags & 1 || DsId ? 3 << 18 : 0) |
                                ((Tess->Flags & 1 || DsId) && LastDraw.Instances > 1 ? 1 << 16 : 0)));
    CHECK(!Registers[0xA2A5]); /* No index resets a patch list. */
    CHECK(RegisterIndex[0xA2AA] == 1);
    CHECK(Registers[0xA290] == DsId && Registers[0xA2A1] == DsId); /* Scenario A, primitive ID. */
    CHECK(Registers[0xC242] == 9 && RegisterIndex[0xC242] == 1);
    CHECK(Registers[0xC24E] == 0x6000 && Registers[0xC24F] == 254 && Registers[0xC250] == (ULONG)(FactorMc >> 8));

    CHECK(Registers[0x2D48] == (ULONG)(Addrs->VsCode >> 8));
    /* An HS with more than 64 VGPRs keeps the LS off CU0 and CU1. */
    CHECK(Registers[0x2D47] == ((Tess->Hs.PgmRsrc1 & 63) > 15 ? 0xFFFC : 0xFFFF));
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

static ULONG TessGsCorrupt; /* 1 + index of the stream-output DWORD that is wrong. */

static VOID ShadeTessellationGeometry(ULONG Submit)
{
    const PS4_TESS_GS_PROBE_CASE *Case = &Ps4TessGsProbeCases[Submit];
    const PS4_TESS_PROBE_CASE *Tess = &Ps4TessProbeCases[Case->TessCase];
    const ULONG Bank = Case->Geometry ? 0x2CC8 : 0x2C48;
    const PS4_TESS_PROBE_SHADER *Ds = &Ps4TessGsProbeShaders[Case->Ds];
    PS4_TESS_PROBE_LAYOUT TessLayout;
    PS4_TESS_GS_PROBE_LAYOUT Layout;
    PULONG Target, Data;
    ULONG X, Y, i;

    CHECK(Submit < RTL_NUMBER_OF(Ps4TessGsProbeCases) && Ps4TessGsProbeLayout(&Layout));
    Ps4TessProbeLayout(&TessLayout);
    CHECK(DrawVertices == Tess->Patches * Ps4TessProbePipelines[Tess->Pipeline].InputPoints);
    CHECK(Registers[0xA2D5] == (Case->Geometry ? 0x1AD : 0x145) && Registers[0xA2A1] == 0);
    CHECK(Registers[Bank + 2] == Ds->Rsrc1 && Registers[Bank + 3] == Ds->Rsrc2);
    CHECK(!memcmp(FromMc((ULONGLONG)Registers[Bank] << 8, Ds->Bytes), Ds->Code, Ds->Bytes));
    if (Case->Geometry)
    {
        const PS4_TESS_PROBE_SHADER *Gs = &Ps4TessGsProbeShaders[Case->Gs], *Copy = &Ps4TessGsProbeShaders[Case->CopyVs];

        CHECK(!memcmp(FromMc((ULONGLONG)Registers[0x2C88] << 8, Gs->Bytes), Gs->Code, Gs->Bytes));
        CHECK(!memcmp(FromMc((ULONGLONG)Registers[0x2C48] << 8, Copy->Bytes), Copy->Code, Copy->Bytes));
        CHECK(Registers[0x2C4B] == Copy->Rsrc2 && Registers[0x2C8B] == Gs->Rsrc2);
        /* The DS finds the ring behind the table that its s[0:1] name: that of the LS. */
        CHECK(Registers[Bank + 4] == Registers[0x2D4C]);
        CHECK(((PULONG)FromMc(Registers[Bank + 4] | (ULONGLONG)Registers[Bank + 5] << 32, 0xB0))[0xA0 / 4] ==
              (ULONG)Gfx3d.TessGsProbeBo.GpuMcAddr);
        /* IA_MULTI_VGT_PARAM: PARTIAL_VS_WAVE_ON and PARTIAL_ES_WAVE_ON, SWITCH_ON_EOI for the ID. */
        CHECK((Registers[0xA2AA] >> 16 & 15) == (Case->TessCase ? 13 : 5));
    }
    Target = FromMc(Gfx3d.TessProbeBo.GpuMcAddr + TessLayout.Target, PS4_TESS_PROBE_TARGET_BYTES);
    for (Y = 0; Y < PS4_TESS_PROBE_ROWS; ++Y)
        for (X = 0; X < PS4_TESS_PROBE_PITCH; ++X)
            Ps4TessProbeExpected(Tess, X, Y, Target + (Y * PS4_TESS_PROBE_PITCH + X) * 4);
    Data = FromMc(Gfx3d.TessGsProbeBo.GpuMcAddr + Layout.Data, PS4_TESS_GS_PROBE_DATA_DWORDS * 4);
    for (i = 0; Case->StreamOutput && i < PS4_TESS_GS_PROBE_DATA_DWORDS; ++i)
        Data[i] = Ps4TessGsProbeExpected(Case, i);
    if (Case->StreamOutput && TessGsCorrupt)
        Data[TessGsCorrupt - 1] ^= 1;
}

/* Runs after a passed tessellation probe, whose allocation it uses. */
static VOID TestTessellationGeometry(VOID)
{
    const PS4_TESS_GS_PROBE_CASE *Case = &Ps4TessGsProbeCases[2];
    ULONG i, Vertices = 0;

    /* The first and the last vertex, and the guards around them. */
    CHECK(Ps4TessGsProbeExpected(Case, 7) == PS4_TESS_PROBE_GUARD && Ps4TessGsProbeExpected(Case, 8) == 0);
    CHECK(Ps4TessGsProbeExpected(Case, 9) == Ps4TessProbeFloatBits(4) &&
          Ps4TessGsProbeExpected(Case, 8 + 4 * 54) == Ps4TessProbeFloatBits(1));
    CHECK(Ps4TessGsProbeExpected(Case, 8 + 4 * 2160 - 4) == Ps4TessProbeFloatBits(39) &&
          Ps4TessGsProbeExpected(Case, 8 + 4 * 2160) == PS4_TESS_PROBE_GUARD);
    for (i = PS4_TESS_GS_PROBE_REGION0; i < PS4_TESS_GS_PROBE_CURSORS; ++i)
        Vertices += Ps4TessGsProbeExpected(Case, i) != PS4_TESS_PROBE_GUARD;
    CHECK(Vertices == 2160);

    Submits = 0;
    Shade = ShadeTessellationGeometry;
    Gfx3d.GeometryGsProbePassed = FALSE;
    CHECK(Ps4Gfx3dProbeTessGeometry(&Gfx3d) == STATUS_NOT_SUPPORTED && !Submits);
    Gfx3d.GeometryGsProbePassed = TRUE;
    CHECK(Ps4Gfx3dProbeTessGeometry(&Gfx3d) == STATUS_SUCCESS && Gfx3d.TessGsProbePassed);
    CHECK(Submits == RTL_NUMBER_OF(Ps4TessGsProbeCases));
    Report("tessellation GS probe");
    CHECK(Ps4Gfx3dProbeTessGeometry(&Gfx3d) == STATUS_INVALID_DEVICE_STATE && !Gfx3d.TessGsProbePassed);
    /* One wrong DWORD, here a cursor, closes the path. Without qualified stream output, its
     * cases do not run, and the path of a GS still opens. */
    Ps4Gmc7VramFree(&Gmc, &Gfx3d.TessGsProbeBo);
    TessGsCorrupt = PS4_TESS_GS_PROBE_CURSORS + 4;
    CHECK(Ps4Gfx3dProbeTessGeometry(&Gfx3d) == STATUS_DATA_ERROR && !Gfx3d.TessGsProbePassed && Submits == 4);
    Submits = 0;
    Ps4Gmc7VramFree(&Gmc, &Gfx3d.TessGsProbeBo);
    Gfx3d.CompiledVsSoProbePassed = FALSE;
    CHECK(Ps4Gfx3dProbeTessGeometry(&Gfx3d) == STATUS_SUCCESS && Gfx3d.TessGsProbePassed && Submits == 2);
    Gfx3d.CompiledVsSoProbePassed = TRUE;
    Gfx3d.TessGsProbePassed = FALSE;
    TessGsCorrupt = Submits = MaxDwords = 0;
    Shade = ShadeTessellation;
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
    TestTessellationGeometry();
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

/* Whether two draws could follow each other without a cache flush. */
static BOOLEAN CanOverlap(const PS4_WDDM_3D_CMD *A, const PS4_WDDM_3D_CMD *B)
{
    PS4_GFX3D_TARGETS Targets[2];
    BOOLEAN First = Ps4Gfx3dGetDrawTargets(A, &Targets[0]), Second = Ps4Gfx3dGetDrawTargets(B, &Targets[1]);

    return First && Second && !memcmp(&Targets[0], &Targets[1], sizeof(Targets[0]));
}

/* The rules of GfxDrawBatch, and what they do to IBs of the real record builder. */
static VOID TestDrawHazards(VOID)
{
    static const ULONG SoloVersions[] = {
        PS4_WDDM_3D_CMD_VERSION_SO, PS4_WDDM_3D_CMD_VERSION_POINT_GS, PS4_WDDM_3D_CMD_VERSION_SO_SLOTS,
        PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS, PS4_WDDM_3D_CMD_VERSION_GS_SO, PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO,
        PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT, PS4_WDDM_3D_CMD_VERSION_TESS, PS4_WDDM_3D_CMD_VERSION_TESS_GS,
        PS4_WDDM_3D_CMD_VERSION_TESS_SO, PS4_WDDM_3D_CMD_VERSION_TESS_MRT, PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT,
        PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO,
        PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PIPELINE_STATS,
        PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_PREDICATE,
        PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR,
        PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_SRV,
        PS4_WDDM_3D_CMD_VERSION | PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH};
    static const ULONG SoloFlags[] = {PS4_3D_DRAW_INDIRECT, PS4_3D_DRAW_OCCLUSION, PS4_3D_DRAW_SO_STATS};
    static const ULONG FlushVersions[] = {PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES,
        PS4_WDDM_3D_CMD_VERSION_PRIMITIVE_ID, PS4_WDDM_3D_CMD_VERSION_ADJACENCY};
    static const ULONG Ops[] = {PS4_3D_OP_COPY_2D, PS4_3D_OP_COPY_LINEAR, PS4_3D_OP_BLT_CONVERT, PS4_3D_OP_DISPATCH,
        PS4_3D_OP_CLEAR_UAV, PS4_3D_OP_BO_CLEAR_RTV, PS4_3D_OP_BO_PROG_DRAW, PS4_3D_OP_TIMESTAMP,
        PS4_3D_OP_REDUCE_OCCLUSION, PS4_3D_OP_RESOLVE_RGBA8, PS4_3D_OP_COPY_MSAA_RGBA8};
    static struct
    {
        PS4_WDDM_3D_CMD Cmd;
        PS4_3D_EXT_HEADER Header;
        PS4_3D_EXT_SECTION Section;
        PS4_3D_SRV_BINDING Srv;
    } Ext;
    static PS4_WDDM_3D_CMD A, B;
    static PS4_WDDM_3D_ADDRS Addrs;
    const ULONGLONG Rtv = 0x1000000, Dsv = 0x2000000, Texture = 0x3000000;
    const PS4_3D_SRV_BINDING Srv = {Texture, PS4_3D_FMT_R8G8B8A8_UNORM, 64, 64, 256, 64 * 256, 0, 1, 1};
    PS4_GPU_ALLOC Slots[2], Code;
    PULONG Ibs[2];
    ULONG Dwords[2], Before, i;

    A.Magic = PS4_WDDM_3D_CMD_MAGIC;
    A.Version = PS4_WDDM_3D_CMD_VERSION;
    A.Size = sizeof(A);
    A.Op = PS4_3D_OP_DRAW;
    A.DrawFlags = PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE;
    A.Topology = PS4_3D_TOPO_TRILIST;
    A.CullMode = PS4_3D_CULL_NONE;
    A.DepthFunc = PS4_3D_CMP_ALWAYS;
    A.VertexOrIndexCount = 3;
    A.InstanceCount = 1;
    A.ColorWriteMask = 0xF;
    A.RtvAddress = Rtv;
    A.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    A.RtvWidth = A.RtvHeight = A.DsvWidth = A.DsvHeight = 64;
    A.RtvPitchBytes = A.DsvPitchBytes = 256;
    A.DsvAddress = Dsv;
    A.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
    A.ViewportWidth = A.ViewportHeight = 64.0f;
    A.ViewportMaxDepth = 1.0f;
    A.PsSrvs[0] = Srv;

    /* Other shaders, buffers and state do not matter. */
    B = A;
    B.Vs.CodeAddress = 0x4000000;
    B.Vs.CodeSizeBytes = 256;
    B.VsCbs[0] = (PS4_3D_BUFFER_BINDING){0x5000000, 4096, 0};
    B.Vbs[0] = (PS4_3D_BUFFER_BINDING){0x6000000, 4096, 16};
    B.PsSrvs[0].Address += 0x100000;
    B.DrawFlags = PS4_3D_DRAW_STENCIL_ENABLE | PS4_3D_DRAW_BLEND_ENABLE | PS4_3D_DRAW_INDEXED;
    B.IndexBufferAddress = 0x7000000;
    B.IndexBufferByteSize = 6;
    CHECK(Ps4Gfx3dIsPlainRecord(&A) && Ps4Gfx3dIsPlainRecord(&B) && CanOverlap(&A, &B) && CanOverlap(&B, &A));

#define HAZARD(...) do { B = A; __VA_ARGS__; CHECK(!CanOverlap(&A, &B) && !CanOverlap(&B, &A)); } while (0)
    /* Other targets, or another view of the same ones. */
    HAZARD(B.RtvAddress += 0x100000);
    HAZARD(B.RtvAddress = 0);
    HAZARD(B.RtvFormat = PS4_3D_FMT_B8G8R8A8_UNORM);
    HAZARD(B.RtvWidth = 32);
    HAZARD(B.RtvHeight = 32);
    HAZARD(B.RtvPitchBytes = 512);
    HAZARD(B.DsvAddress += 0x100000);
    HAZARD(B.DsvAddress = 0);
    HAZARD(B.DsvFormat = PS4_3D_FMT_D32_FLOAT);
    HAZARD(B.DsvStencilOffset = 0x1000);
    HAZARD(B.DrawFlags = 0); /* Its flush would not cover the depth caches. */
    HAZARD(B.Version = PS4_WDDM_3D_CMD_VERSION_MRT;
           B.Mrt.Rtvs[2] = (PS4_3D_RTV_BINDING){Rtv + 0x100000, PS4_3D_FMT_R8G8B8A8_UNORM, 64, 64, 256, 0xF});
    /* A target that the draw also reads: first and last byte of color, depth and stencil. */
    HAZARD(B.PsSrvs[0].Address = Rtv);
    HAZARD(B.PsSrvs[15] = Srv; B.PsSrvs[15].Address = Rtv - 64 * 256 + 256);
    HAZARD(B.PsSrvs[1] = Srv; B.PsSrvs[1].Address = Dsv + 64 * 256);
    HAZARD(B.PsSrvs[1] = Srv; B.PsSrvs[1].Address = Rtv - 0x100000; B.PsSrvs[1].PitchBytes = 3); /* Unknown size. */
    HAZARD(B.Vbs[3] = (PS4_3D_BUFFER_BINDING){Rtv + 64 * 256 - 1, 4, 4});
    HAZARD(B.VsCbs[13] = (PS4_3D_BUFFER_BINDING){Dsv + 64 * 256 + 64 * 64 - 1, 16, 0});
    HAZARD(B.PsCbs[13] = (PS4_3D_BUFFER_BINDING){Dsv - 1, 2, 0});
    HAZARD(B.DrawFlags |= PS4_3D_DRAW_INDEXED; B.IndexBufferAddress = Rtv - 2; B.IndexBufferByteSize = 4);
    HAZARD(B.DrawFlags |= PS4_3D_DRAW_INDEXED; B.IndexBufferAddress = Rtv - 8; B.StartVertexOrIndex = 1);
    HAZARD(B.Ps.CodeAddress = Rtv; B.Ps.CodeSizeBytes = 256);
    HAZARD(B.PsSamplers[2].AddressU = PS4_3D_ADDR_BORDER; B.PsSamplers[2].BorderColor[0] = 0.5f);
    HAZARD(B.VsSamplers[2].AddressU = PS4_3D_ADDR_BORDER; B.VsSamplers[2].BorderColor[0] = 0.5f);
    HAZARD(B.RtvAddress = B.DsvAddress = 0);
    for (i = 0; i < RTL_NUMBER_OF(FlushVersions); ++i)
    {
        HAZARD(B.Version |= FlushVersions[i]);
        CHECK(Ps4Gfx3dIsPlainRecord(&B));
    }
#undef HAZARD

    /* Right next to the targets is no hazard. */
    B = A;
    B.PsSrvs[1] = B.PsSrvs[2] = Srv;
    B.PsSrvs[1].Address = Rtv - 64 * 256;
    B.PsSrvs[2].Address = Rtv + 64 * 256;
    B.VsCbs[1] = (PS4_3D_BUFFER_BINDING){Dsv + 64 * 256 + 64 * 64, 16, 0};
    CHECK(CanOverlap(&A, &B));

    /* Records that get a submission of their own. */
    for (i = 0; i < RTL_NUMBER_OF(SoloVersions); ++i)
    {
        B = A;
        B.Version = SoloVersions[i];
        CHECK(!Ps4Gfx3dIsPlainRecord(&B) && !CanOverlap(&B, &B));
    }
    for (i = 0; i < RTL_NUMBER_OF(SoloFlags); ++i)
    {
        B = A;
        B.DrawFlags |= SoloFlags[i];
        CHECK(!Ps4Gfx3dIsPlainRecord(&B) && !CanOverlap(&B, &B));
    }
    for (i = 0; i < RTL_NUMBER_OF(Ops); ++i)
    {
        B = A;
        B.Op = Ops[i];
        CHECK(!Ps4Gfx3dIsPlainRecord(&B) && !CanOverlap(&B, &B));
    }
    B = A;
    B.Op = PS4_3D_OP_CLEAR_DSV;
    CHECK(Ps4Gfx3dIsPlainRecord(&B) && !CanOverlap(&B, &B));
    B.Version |= PS4_WDDM_3D_CMD_VERSION_PREDICATE;
    CHECK(!Ps4Gfx3dIsPlainRecord(&B));

    /* The sections behind the record. */
    Ext.Cmd = A;
    Ext.Cmd.Size = sizeof(Ext);
    Ext.Header = (PS4_3D_EXT_HEADER){PS4_3D_EXT_MAGIC, 1};
    Ext.Section = (PS4_3D_EXT_SECTION){PS4_3D_EXT_STAGE_PS, 16, 1, 0};
    Ext.Srv = Srv;
    CHECK(Ps4WddmRecordSize(&Ext.Cmd, sizeof(Ext)) == sizeof(Ext) && CanOverlap(&A, &Ext.Cmd));
    Ext.Srv.Address = Rtv;
    CHECK(Ps4Gfx3dIsPlainRecord(&Ext.Cmd) && !CanOverlap(&A, &Ext.Cmd));
    Ext.Srv.Address = Texture;
    Ext.Section = (PS4_3D_EXT_SECTION){PS4_3D_EXT_STAGE_PS_UAV, 0, 1, 0};
    CHECK(!Ps4Gfx3dIsPlainRecord(&Ext.Cmd));
    Ext.Section.Stage = PS4_3D_EXT_STAGE_SCRATCH;
    CHECK(!Ps4Gfx3dIsPlainRecord(&Ext.Cmd));

    /* The real IBs: only the flush behind the first and the invalidation in the second go. */
    CHECK(Allocate(4096, 4096, &Code) == STATUS_SUCCESS);
    A.PsSrvs[0].Address = 0;
    A.Vs.CodeSizeBytes = 4;
    Addrs.Rtv = Rtv;
    Addrs.Dsv = Dsv;
    Addrs.VsCode = Code.GpuMcAddr;
    InterlockedExchange(&Gfx3d.WddmNeedsClearState, 1);
    for (i = 0; i < 2; ++i)
    {
        ULONGLONG IbMc;

        CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slots[i]) == STATUS_SUCCESS);
        CHECK(Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, &A, &Addrs, TRUE, Slots[i].CpuVa, Slots[i].GpuMcAddr,
                                     PS4_WDDM_GFX_IB_SLOT_SIZE, &IbMc, &Dwords[i]) == STATUS_SUCCESS);
        Ibs[i] = (PULONG)((PUCHAR)Slots[i].CpuVa + (IbMc - Slots[i].GpuMcAddr));
    }
    CHECK(Dwords[0] == Dwords[1] + 2); /* CLEAR_STATE */
    Before = Dwords[1];
    CHECK(!Ps4Gfx3dJoinDraws(Ibs[1], &Dwords[1], Ibs[0], Dwords[0]) && Dwords[1] == Before);
    CHECK(Ps4Gfx3dJoinDraws(Ibs[0], &Dwords[0], Ibs[1], Dwords[1]) && Dwords[0] == Before + 2 - 9 &&
          Dwords[1] == Before);
    CHECK(Ibs[0][Dwords[0] - 3] == PM4_PACKET3(PM4_DRAW_INDEX_AUTO, 1UL)); /* The last packet is the draw. */
    CHECK(Ibs[1][3] == PM4_PACKET3(PM4_NOP, 3UL) && Ibs[1][8] >> 30 == 3);
    CHECK(Ibs[1][Before - 5] == PM4_PACKET3(PM4_SURFACE_SYNC, 3UL));
    CHECK(!Ps4Gfx3dJoinDraws(Ibs[0], &Dwords[0], Ibs[1], Dwords[1])); /* Once only. */
    printf("PASS: draw hazards\n");
}

/* The HTILE state of draws and clears, and that a record without it does not change. */
static VOID TestHtile(VOID)
{
    static const struct { ULONG Format, Pitch, Height, Reset, ZInfo, StencilInfo, Surface; } Cases[] = {
        {PS4_3D_FMT_D32_FLOAT, 2560, 360, 0xFFFC000F, 0xA0500003, 0x20000000, 0},
        {PS4_3D_FMT_D16_UNORM, 1280, 360, 0xFFFC000F, 0xA0500001, 0x20000000, 0},
        {PS4_3D_FMT_D24_UNORM_S8_UINT, 2560, 360, 0xFFFFF30F, 0xA0500003, 0x00500001, 0},
        {PS4_3D_FMT_D32_FLOAT_S8X24_UINT, 7680, 1096, 0xFFFFF30F, 0xA0500003, 0x00500001, 2}};
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static ULONG Plain[0x10000];
    PS4_GFX3D_TARGETS First, Second;
    PS4_GPU_ALLOC Slot, Target;
    ULONGLONG Offset, Bytes, j;
    PULONG Words;
    ULONG i, Op;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(16UL << 20, 4096, &Target) == STATUS_SUCCESS);
    for (i = 0; i < RTL_NUMBER_OF(Cases); ++i)
    {
        memset(&Cmd, 0, sizeof(Cmd));
        memset(&Addrs, 0, sizeof(Addrs));
        Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
        Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
        Cmd.Size = sizeof(Cmd);
        Cmd.Topology = PS4_3D_TOPO_TRILIST;
        Cmd.CullMode = PS4_3D_CULL_NONE;
        Cmd.DepthFunc = PS4_3D_CMP_LESS;
        Cmd.VertexOrIndexCount = 3;
        Cmd.InstanceCount = 1;
        Cmd.DsvFormat = Cases[i].Format;
        Cmd.DsvWidth = 600;
        Cmd.DsvHeight = Cases[i].Height;
        Cmd.DsvPitchBytes = Cases[i].Pitch;
        Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
        Cmd.ViewportMaxDepth = Cmd.ClearDepth = 1.0f;
        Cmd.ClearFlags = PS4_3D_CLEAR_DEPTH;
        Cmd.Vs.CodeSizeBytes = 4;
        Addrs.VsCode = Target.GpuMcAddr;
        Cmd.DsvAddress = Addrs.Dsv = Target.GpuMcAddr + 0x10000;
        for (Op = 0; Op < 2; ++Op)
        {
            Cmd.Op = Op ? PS4_3D_OP_DRAW : PS4_3D_OP_CLEAR_DSV;
            Cmd.DrawFlags = Op ? PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE : 0;
            Addrs.DsvHtile = 0;
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
            memcpy(Plain, Registers, sizeof(Plain));
            CHECK(!Registers[0xA000] && !Registers[0xA003] && !Registers[0xA005] && !Registers[0xA2AF] &&
                  !(Registers[0xA010] >> 29 & 1));

            Cmd.DrawFlags |= PS4_3D_DRAW_HTILE | (Op ? 0 : PS4_3D_DRAW_HTILE_RESET);
            CHECK(Ps4WddmRecordHtile(&Cmd, &Offset, &Bytes) && !(Offset & 2047));
            Addrs.DsvHtile = Addrs.Dsv + Offset;
            Words = (PULONG)((PUCHAR)Target.CpuVa + 0x10000 + Offset);
            CHECK(0x10000 + Offset + Bytes + 4 <= Target.Size);
            Words[-1] = Words[Bytes / 4] = 0x12345678;
            for (j = 0; j < Bytes / 4; ++j)
                Words[j] = 0xCCCCCCCC;
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
            /* Only the reset of the clear writes, and all of it. */
            CHECK(Words[-1] == 0x12345678 && Words[Bytes / 4] == 0x12345678);
            for (j = 0; j < Bytes / 4; ++j)
                CHECK(Words[j] == (Op ? 0xCCCCCCCC : Cases[i].Reset));
            CHECK(Registers[0xA000] == 0x60); /* DB_RENDER_CONTROL: the planes stay expanded. */
            CHECK(Registers[0xA003] == 0x28); /* DB_RENDER_OVERRIDE: no HiS. */
            CHECK(Registers[0xA005] == (ULONG)(Addrs.DsvHtile >> 8) && Registers[0xA2AF] == Cases[i].Surface);
            CHECK(Registers[0xA010] == Cases[i].ZInfo && Registers[0xA011] == Cases[i].StencilInfo);
            /* Nothing else differs from the record without HTILE. */
            Plain[0xA000] = Registers[0xA000], Plain[0xA003] = Registers[0xA003], Plain[0xA005] = Registers[0xA005];
            Plain[0xA010] = Registers[0xA010], Plain[0xA011] = Registers[0xA011], Plain[0xA2AF] = Registers[0xA2AF];
            CHECK(!memcmp(Plain, Registers, sizeof(Plain)));
        }
    }

    /* Draws with HTILE overlap each other, but not one without. */
    CHECK(CanOverlap(&Cmd, &Cmd) && Ps4Gfx3dGetDrawTargets(&Cmd, &First));
    CHECK(First.DsvHtileOffset == Offset && First.Slots[PS4_3D_MAX_RTVS].Bytes == Offset + Bytes);
    Cmd.DrawFlags &= ~PS4_3D_DRAW_HTILE;
    CHECK(Ps4Gfx3dGetDrawTargets(&Cmd, &Second) && memcmp(&First, &Second, sizeof(First)));
    printf("PASS: HTILE state\n");
}

/* The stages that the last draw ran, by the register that holds their table pointer. */
static ULONG ScratchTables(const PS4_WDDM_3D_CMD *Cmd, ULONG (*Tables)[2])
{
    const BOOLEAN Tess = PS4_WDDM_3D_CMD_HAS_TESS(Cmd);
    const BOOLEAN Gs = PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd) ||
                       (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent);
    ULONG Count = 0;

    if (Tess)
    {
        Tables[Count][0] = 0x2D4C; /* LS */
        Tables[Count++][1] = PS4_3D_VS_TBL_SCRATCH;
        Tables[Count][0] = 0x2D0C; /* HS */
        Tables[Count++][1] = PS4_3D_PS_TBL_SCRATCH;
    }
    Tables[Count][0] = Gs ? 0x2CCC : 0x2C4C; /* ES or VS, a DS after tessellation. */
    Tables[Count++][1] = PS4_3D_VS_TBL_SCRATCH;
    if (Gs)
    {
        Tables[Count][0] = 0x2C8C + 8; /* GS */
        Tables[Count++][1] = PS4_3D_PS_TBL_SCRATCH;
    }
    if (Cmd->Ps.CodeSizeBytes)
    {
        Tables[Count][0] = 0x2C0C; /* PS */
        Tables[Count++][1] = PS4_3D_PS_TBL_SCRATCH;
    }
    return Count;
}

static PS4_3D_SRV_BINDING *AppendSection(PS4_WDDM_3D_CMD *Cmd, ULONG Stage, ULONG FirstSlot)
{
    PS4_3D_EXT_HEADER *Header = (PS4_3D_EXT_HEADER *)(Cmd + 1);
    PS4_3D_EXT_SECTION *Section;

    if (Cmd->Size == sizeof(*Cmd))
    {
        *Header = (PS4_3D_EXT_HEADER){PS4_3D_EXT_MAGIC, 0};
        Cmd->Size += sizeof(*Header);
    }
    Section = (PS4_3D_EXT_SECTION *)((PUCHAR)Cmd + Cmd->Size);
    *Section = (PS4_3D_EXT_SECTION){Stage, FirstSlot, 1, 0};
    memset(Section + 1, 0, sizeof(PS4_3D_SRV_BINDING));
    ++Header->SectionCount;
    Cmd->Size += sizeof(*Section) + sizeof(PS4_3D_SRV_BINDING);
    return (PS4_3D_SRV_BINDING *)(Section + 1);
}

static const ULONGLONG ScratchMc = 0xAB12345600ULL;
static const ULONG ScratchDesc[4] = {0x12345600, 0x800000AB, 0xFFFFFFFF, 0x00EA7FAC};

/* A draw with a scratch ring has the state of the same draw without one, except for the
 * ring registers and the V# that each stage finds in the table it receives. */
static VOID CheckScratchDraw(const PS4_WDDM_3D_CMD *Base, const PS4_WDDM_3D_ADDRS *BaseAddrs,
                             const PS4_GPU_ALLOC *Slot)
{
    static struct { PS4_WDDM_3D_CMD Cmd; UCHAR Ext[256]; } Record;
    static ULONG Reference[0x10000];
    static UCHAR Tables[PS4_3D_TESS_TBL_END];
    const BOOLEAN GsProbe = Gfx3d.GeometryGsProbePassed;
    PS4_WDDM_3D_CMD *Cmd = &Record.Cmd;
    PS4_WDDM_3D_ADDRS Addrs = *BaseAddrs;
    PS4_3D_SRV_BINDING *Ring;
    ULONG Stages[5][2], Count, With, i, j, VsFrame;

    for (VsFrame = 0; VsFrame < 2; ++VsFrame)
    {
        *Cmd = *Base;
        if (VsFrame && (PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_GS_SO ||
                        PS4_WDDM_3D_CMD_LAYOUT_VERSION(Cmd) == PS4_WDDM_3D_CMD_VERSION_TESS_SO ||
                        PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(Cmd)))
            break;
        /* Only a GS that takes a table can use scratch. */
        Gfx3d.GeometryGsProbePassed = TRUE;
        if (PS4_WDDM_3D_CMD_HAS_POINT_GS(Cmd))
            Cmd->PointGs.Gs.PgmRsrc2 = PS4_3D_GS_TABLE_USER_SGPRS << 1;
        else if (PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd) && Cmd->GsSo.GeometryPresent)
            Cmd->GsSo.Geometry.Gs.PgmRsrc2 = PS4_3D_GS_TABLE_USER_SGPRS << 1;
        if (VsFrame)
            AppendSection(Cmd, PS4_3D_EXT_STAGE_VS, 0);
        for (With = 0; With < 2; ++With)
        {
            if (With)
            {
                Ring = AppendSection(Cmd, PS4_3D_EXT_STAGE_SCRATCH, 0);
                Ring->Address = Addrs.Scratch = ScratchMc;
                Ring->Flags = PS4_3D_SRV_FLAG_BUFFER;
                Ring->Width = 5 * 1024;
                Ring->ByteSize = 64 << 20;
                Cmd->Vs.PgmRsrc2 |= PS4_3D_RSRC2_SCRATCH_EN;
                CHECK(Ps4WddmRecordSize(Cmd, sizeof(Record)) == Cmd->Size && Ps4WddmValidExtLayout(Cmd));
                Gfx3d.ShaderScratchEnabled = FALSE;
                CHECK(BuildDraw(Cmd, &Addrs, Slot) == STATUS_NOT_SUPPORTED);
                Gfx3d.ShaderScratchEnabled = TRUE;
                Addrs.Scratch = 0;
                CHECK(BuildDraw(Cmd, &Addrs, Slot) == STATUS_INVALID_PARAMETER);
                Addrs.Scratch = ScratchMc;
            }
            memset(Shadow, 0, sizeof(Shadow));
            Shadow[0x2C47] = 0x1C;
            memset(Slot->CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
            CHECK(BuildDraw(Cmd, &Addrs, Slot) == STATUS_SUCCESS);
            if (!With)
            {
                memcpy(Reference, Registers, sizeof(Reference));
                memcpy(Tables, Slot->CpuVa, sizeof(Tables));
                CHECK(Registers[0xA1BA] == 0 && Registers[0x2C47] == 0x1C);
            }
        }
        /* 576 waves of 5 KiB. */
        CHECK(Registers[0xA1BA] == (576 | 5 << 12) && Registers[0x2C47] == 0);
        Count = ScratchTables(Cmd, Stages);
        for (i = 0; i < Count; ++i)
        {
            const ULONG Offset = Registers[Stages[i][0]] - (ULONG)Slot->GpuMcAddr + Stages[i][1];

            CHECK(Registers[Stages[i][0] + 1] == (ULONG)(Slot->GpuMcAddr >> 32));
            CHECK(Offset < sizeof(Tables) && !memcmp((PUCHAR)Slot->CpuVa + Offset, ScratchDesc, 16));
            memcpy(Tables + Offset, ScratchDesc, 16);
        }
        /* Nothing that a stage reads has moved or changed. */
        for (i = 0; i < Count; ++i)
        {
            const ULONG Offset = Registers[Stages[i][0]] - (ULONG)Slot->GpuMcAddr;

            CHECK(!memcmp((PUCHAR)Slot->CpuVa + Offset, Tables + Offset,
                          Stages[i][1] == PS4_3D_VS_TBL_SCRATCH ? 0x300 : 0x500));
        }
        for (i = 0; i < RTL_NUMBER_OF(Registers); ++i)
            if (Registers[i] != Reference[i] && i != 0xA1BA && i != 0x2C47)
            {
                /* RSRC2 of the vertex shader, wherever it runs. */
                for (j = 0; j < 3 && i != (0x2C4BUL + (ULONG[]){0, 0x80, 0x100}[j]); ++j)
                    ;
                CHECK(j < 3 && Registers[i] == (Reference[i] | PS4_3D_RSRC2_SCRATCH_EN));
            }
    }
    Gfx3d.GeometryGsProbePassed = GsProbe;
    Gfx3d.ShaderScratchEnabled = FALSE;
}

static ULONG NoTargetDraws;

/* UAVs of the pixel shader change only the depth order and their own table, in every layout. */
static VOID CheckPsUavDraw(const PS4_WDDM_3D_CMD *Base, const PS4_WDDM_3D_ADDRS *Addrs, const PS4_GPU_ALLOC *Slot)
{
    static struct { PS4_WDDM_3D_CMD Cmd; UCHAR Ext[512]; } Record;
    static ULONG Reference[0x10000];
    static UCHAR Tables[PS4_WDDM_3D_SLOT_IB_OFF];
    const ULONGLONG Mc = 0x1234567804ULL;
    const BOOLEAN Gate = Gfx3d.ExperimentalPsUavsEnabled;
    PS4_WDDM_3D_CMD *Cmd = &Record.Cmd;
    PS4_3D_SRV_BINDING *Uav;
    const ULONG *Table = (const ULONG *)((PUCHAR)Slot->CpuVa + PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_UAV_TBL_OFFSET);
    const ULONG *Dims = (const ULONG *)((PUCHAR)Slot->CpuVa + PS4_WDDM_3D_SLOT_PS_TBL_OFF + PS4_3D_PS_UAV_DIM_OFFSET);
    const ULONG *Counters = (const ULONG *)((PUCHAR)Slot->CpuVa + PS4_WDDM_3D_SLOT_PS_TBL_OFF +
                                            PS4_3D_PS_UAV_COUNTER_OFFSET);
    const ULONG Counter = PS4_3D_PS_UAV_COUNTER_SLOT(6);
    ULONG i;

    *Cmd = *Base;
    if (Cmd->Ps.CodeSizeBytes == 0)
        return;
    memset(Shadow, 0, sizeof(Shadow));
    memset(Slot->CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
    CHECK(BuildDraw(Cmd, Addrs, Slot) == STATUS_SUCCESS);
    memcpy(Reference, Registers, sizeof(Reference));
    memcpy(Tables, Slot->CpuVa, sizeof(Tables));

    Uav = AppendSection(Cmd, PS4_3D_EXT_STAGE_PS_UAV, 7);
    *Uav = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R32_UINT, .Width = 4, .Height = 1,
        .PitchBytes = 24, .ByteSize = 96, .Flags = PS4_3D_SRV_FLAG_BUFFER | PS4_3D_PS_UAV_FLAG_STRUCTURED,
        .DepthOrArray = 1, .MipLevels = 1};
    CHECK(Ps4WddmRecordSize(Cmd, sizeof(Record)) == Cmd->Size && Ps4WddmValidExtLayout(Cmd));
    Gfx3d.ExperimentalPsUavsEnabled = FALSE;
    CHECK(BuildDraw(Cmd, Addrs, Slot) == STATUS_NOT_SUPPORTED);
    Gfx3d.ExperimentalPsUavsEnabled = TRUE;
    memset(Shadow, 0, sizeof(Shadow));
    memset(Slot->CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
    CHECK(BuildDraw(Cmd, Addrs, Slot) == STATUS_SUCCESS);
    Ps4Gfx3dResetExtSrvTables(Cmd, Slot->CpuVa);
    CHECK(Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, 7, Uav, Mc, FALSE, Slot->CpuVa));
    CHECK(!Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, 7, Uav, Mc + 1, FALSE, Slot->CpuVa));
    for (i = 0; i < 7 * 8; ++i)
        CHECK(Table[i] == 0);
    CHECK(Table[56] == 0x34567804 && Table[57] == (0x12 | 24 << 16) && Table[58] == 4);
    for (i = 0; i < 7 * 4; ++i)
        CHECK(Dims[i] == 0);
    CHECK(Dims[28] == 4);
    for (i = 0; i < 8 * 4; ++i)
        CHECK(Counters[i] == 0);
    CHECK(Registers[mmSPI_SHADER_USER_DATA_PS_0] == (ULONG)Slot->GpuMcAddr + PS4_WDDM_3D_SLOT_PS_TBL_OFF);
    CHECK((Registers[mmDB_SHADER_CONTROL] & (CIK_DB_SHADER_EARLY_Z_THEN_LATE_Z | CIK_DB_SHADER_EXEC_ON_HIER_FAIL |
                                             CIK_DB_SHADER_EXEC_ON_NOOP)) ==
          (CIK_DB_SHADER_EXEC_ON_HIER_FAIL | CIK_DB_SHADER_EXEC_ON_NOOP));
    for (i = 0; i < RTL_NUMBER_OF(Registers); ++i)
        CHECK(Registers[i] == Reference[i] || i == mmDB_SHADER_CONTROL);
    /* The tables of the other stages are where they were. */
    memcpy(Tables + PS4_WDDM_3D_SLOT_PS_UAV_OFF, (PUCHAR)Slot->CpuVa + PS4_WDDM_3D_SLOT_PS_UAV_OFF, 8 * 32);
    memcpy(Tables + PS4_WDDM_3D_SLOT_PS_UAV_DIM_OFF, (PUCHAR)Slot->CpuVa + PS4_WDDM_3D_SLOT_PS_UAV_DIM_OFF, 8 * 16);
    memcpy(Tables + PS4_WDDM_3D_SLOT_PS_UAV_COUNTER_OFF, Counters, 8 * 16);
    CHECK(!memcmp(Slot->CpuVa, Tables, sizeof(Tables)));
    /* Without a view, a texture has a descriptor with a type and without a size. */
    *Uav = (PS4_3D_SRV_BINDING){.Flags = PS4_3D_PS_UAV_NULL_IMAGE};
    Ps4Gfx3dResetExtSrvTables(Cmd, Slot->CpuVa);
    for (i = 0; i < 8 * 8; ++i)
        CHECK(Table[i] == (i == 59 ? CIK_SQ_RSRC_IMG_1D << 28 : 0));
    CHECK(Dims[28] == 0);
    *Uav = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R32_UINT, .Width = 24, .Height = 12,
        .PitchBytes = 256, .ByteSize = 3 * 256 * 12, .DepthOrArray = 3, .MipLevels = 1,
        .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D)};
    CHECK(!Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, 7, Uav, Mc, FALSE, Slot->CpuVa));
    CHECK(Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, 7, Uav, Mc & ~255ULL, FALSE, Slot->CpuVa));
    CHECK(Table[56] == 0x12345678 && Table[59] >> 28 == CIK_SQ_RSRC_IMG_3D);
    CHECK(Dims[28] == 24 && Dims[29] == 12 && Dims[30] == 3 && Dims[31] == 1);
    /* The slots behind the eight views hold raw buffers of four bytes, and nothing else. */
    memcpy(Tables, Slot->CpuVa, sizeof(Tables));
    CHECK(!Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, Counter, Uav, Mc & ~255ULL, FALSE, Slot->CpuVa));
    *Uav = (PS4_3D_SRV_BINDING){.Address = 1, .Format = PS4_3D_FMT_R32_UINT, .Width = 2, .Height = 1,
        .PitchBytes = 4, .ByteSize = 8, .Flags = PS4_3D_SRV_FLAG_BUFFER, .DepthOrArray = 1, .MipLevels = 1};
    CHECK(!Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, Counter, Uav, Mc, FALSE, Slot->CpuVa));
    CHECK(!memcmp(Slot->CpuVa, Tables, sizeof(Tables)));
    Uav->Width = 1;
    Uav->ByteSize = PS4_3D_CS_COUNTER_BYTES;
    CHECK(Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, PS4_3D_EXT_STAGE_PS_UAV, Counter, Uav, Mc, FALSE, Slot->CpuVa));
    CHECK(Counters[24] == 0x34567804 && Counters[25] == 0x12 && Counters[26] == 4);
    memcpy(Tables + PS4_WDDM_3D_SLOT_PS_UAV_COUNTER_OFF + 6 * 16, Counters + 24, 16);
    CHECK(!memcmp(Slot->CpuVa, Tables, sizeof(Tables)));
    /* An image type in such a slot changes no other table. */
    *Uav = (PS4_3D_SRV_BINDING){.Flags = PS4_3D_PS_UAV_NULL_IMAGE};
    ((PS4_3D_EXT_SECTION *)Uav)[-1].FirstSlot = Counter;
    memset(Tables + PS4_WDDM_3D_SLOT_PS_UAV_DIM_OFF, 0, PS4_WDDM_3D_SLOT_SCRATCH_OFF - PS4_WDDM_3D_SLOT_PS_UAV_DIM_OFF);
    Ps4Gfx3dResetExtSrvTables(Cmd, Slot->CpuVa);
    CHECK(!memcmp(Slot->CpuVa, Tables, sizeof(Tables)));
    if (!Addrs->Mrt && !Addrs->Dsv && !PS4_WDDM_3D_CMD_HAS_GS_SO(Cmd))
    {
        /* Writes to memory are a reason to draw without any target. */
        PS4_WDDM_3D_ADDRS Plain = *Addrs;

        Plain.Rtv = Cmd->RtvAddress = 0;
        DrawVertices = 0;
        CHECK(BuildDraw(Cmd, &Plain, Slot) == STATUS_SUCCESS && DrawVertices != 0);
        CHECK((Registers[mmCB_TARGET_MASK] & 0xF) == 0);
        NoTargetDraws++;
    }
    Gfx3d.ExperimentalPsUavsEnabled = Gate;
}

static VOID TestTessellationDraws(VOID)
{
    static const ULONG HsBlocks[] = {15, 16, 0, 63}; /* 64, 68, 4 and 256 VGPRs */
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
    for (i = 0; i < RTL_NUMBER_OF(HsBlocks); ++i)
    {
        Cmd.Tess.Hs.PgmRsrc1 = 0x2C0180 | HsBlocks[i];
        CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && Registers[0x2D47] == (i & 1 ? 0xFFFC : 0xFFFF));
        CheckTessState(&Cmd, &Addrs, 1);
    }
    Cmd.Tess.Hs.PgmRsrc1 = 0;
    /* An indexed indirect draw has the most packets. */
    Cmd.DrawFlags |= PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDEX_32BIT | PS4_3D_DRAW_INDIRECT | PS4_3D_DRAW_VS_INSTANCED;
    Cmd.IndirectBufferByteSize = 20;
    Cmd.IndexBufferByteSize = 4096;
    Cmd.IndirectBufferAddress = Addrs.Indirect = Target.GpuMcAddr + 0x3100;
    Cmd.IndexBufferAddress = Addrs.Ib = Target.GpuMcAddr + 0x4000;
    *(ULONG *)FromMc(Addrs.Indirect + 4, 4) = 2;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && LastDraw.Indirect && LastDraw.Indexed);
    CheckTessState(&Cmd, &Addrs, 1);
    Cmd.DrawFlags &= ~(PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDEX_32BIT | PS4_3D_DRAW_INDIRECT | PS4_3D_DRAW_VS_INSTANCED);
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

/* Registers that belong to tessellation, by the state that a draw without it leaves. */
static BOOLEAN IsTessRegister(ULONG Register)
{
    return (Register >= 0x2D00 && Register < 0x2D80) ||    /* HS and LS */
           Register == 0xA286 || Register == 0xA287 ||     /* HOS tessellation levels */
           Register == 0xA2D5 || Register == 0xA2D6 || Register == 0xA2DB || /* Stages, LS_HS_CONFIG, TF_PARAM */
           Register == 0xA2AA || Register == 0xA2A5 ||     /* IA_MULTI_VGT_PARAM, MULTI_PRIM_IB_RESET_EN */
           Register == 0xC242 || (Register >= 0xC24E && Register <= 0xC250); /* Patches, factor ring */
}

/* A GS and stream output behind the DS take the state of the paths without tessellation,
 * which have run on a console. Only the hardware stage of the DS and the state of the
 * tessellator may differ. */
static VOID TestTessellationGeometryDraws(VOID)
{
    enum { GS, GS_SO, DS_SO, CASES };
    static const ULONG Versions[CASES][2] = {
        {PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS, PS4_WDDM_3D_CMD_VERSION_TESS_GS},
        {PS4_WDDM_3D_CMD_VERSION_GS_SO, PS4_WDDM_3D_CMD_VERSION_TESS_SO},
        {PS4_WDDM_3D_CMD_VERSION_GS_SO, PS4_WDDM_3D_CMD_VERSION_TESS_SO},
    };
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static ULONG Reference[0x10000];
    PS4_GPU_ALLOC Slot, Target;
    ULONG Case, Tess, i, EsGsBytes, GsVsBytes;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(24UL << 20, 4096, &Target) == STATUS_SUCCESS);
    for (Case = 0; Case < CASES; ++Case)
    {
        for (Tess = 0; Tess < 2; ++Tess)
        {
            const ULONG Bank = Case == DS_SO ? 0x2C48 : 0x2CC8, DsTable = PS4_3D_TESS_DS_TBL_OFFSET;
            PS4_3D_POINT_GS_DRAW *Geometry = Case == GS ? &Cmd.PointGs : &Cmd.GsSo.Geometry;
            PS4_3D_TESS_DRAW *Patch = &Cmd.TessGs.Tess;
            const ULONG *Table;

            memset(&Cmd, 0, sizeof(Cmd));
            memset(&Addrs, 0, sizeof(Addrs));
            memset(Shadow, 0, sizeof(Shadow));
            memset(Slot.CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
            Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
            Cmd.Size = sizeof(Cmd);
            Cmd.Op = PS4_3D_OP_DRAW;
            Cmd.Version = Versions[Case][Tess];
            Cmd.Topology = PS4_3D_TOPO_TRILIST;
            Cmd.VertexOrIndexCount = 48;
            Cmd.InstanceCount = 1;
            Cmd.CullMode = PS4_3D_CULL_NONE;
            Cmd.ColorWriteMask = 0xF;
            Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
            Cmd.RtvWidth = Cmd.RtvHeight = 64;
            Cmd.RtvPitchBytes = 256;
            Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
            Cmd.ViewportMaxDepth = 1.0f;
            Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = 4;
            Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1;
            Cmd.Vs.PgmRsrc2 = Case == DS_SO && !Tess ? 0x1F20 : 0x20;
            Cmd.Ps.PsInputEna = 2;
            Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr;
            Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x100;
            Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0x10000;
            if (Case != DS_SO)
            {
                Geometry->Gs.CodeAddress = Addrs.GsCode = Target.GpuMcAddr + 0x400;
                Geometry->GsCopyVs.CodeAddress = Addrs.GsCopyVsCode = Target.GpuMcAddr + 0x500;
                Geometry->RingAddress = Addrs.PointGsRing = Target.GpuMcAddr + 0x100000;
                Geometry->Gs.CodeSizeBytes = Geometry->GsCopyVs.CodeSizeBytes = 4;
                Geometry->Gs.PgmRsrc2 = 8 << 1;
                Geometry->GsCopyVs.PgmRsrc2 = Case == GS_SO ?
                    PS4_3D_GS_COPY_VS_SO_USER_SGPRS << 1 | PS4_3D_VS_RSRC2_SO_BITS : PS4_3D_GS_COPY_VS_USER_SGPRS << 1;
                Geometry->EsItemDwords = Geometry->GsVertexDwords = 8;
                Geometry->MaxVertices = Geometry->InputVertices = 3;
                Geometry->OutputPrimitive = 2;
                Geometry->Instances = 1;
                CHECK(Ps4WddmGeometryGsRingSizes(3, 8, 8, 3, &EsGsBytes, &GsVsBytes, &Geometry->RingBytes));
            }
            if (Case != GS)
            {
                Cmd.GsSo.GeometryPresent = Case == GS_SO;
                Cmd.GsSo.Targets[1] = (PS4_3D_SO_TARGET){.BufferAddress = Target.GpuMcAddr + 0x20000,
                    .CursorAddress = Target.GpuMcAddr + 0x30000, .BufferBytes = 4096, .StrideBytes = 16, .Enabled = 1};
                Addrs.SoBuffers[1] = Target.GpuMcAddr + 0x20000;
                Addrs.SoCursors[1] = Target.GpuMcAddr + 0x30000;
            }
            if (Tess)
            {
                Cmd.Topology = PS4_3D_TOPO_PATCHLIST;
                Patch->Hs.CodeSizeBytes = Patch->Ds.CodeSizeBytes = 4;
                Patch->Hs.PgmRsrc2 = 0xA0;
                Patch->Ds.PgmRsrc2 = Case == DS_SO ? 0x1FA0 : 0xA0;
                Patch->Ds.PgmRsrc1 = 2UL << 24;
                Patch->RingBytes = PS4_GFX7_TESS_RING_BYTES;
                Patch->Config = Ps4WddmTessConfig(2, 1, 3, 3, 3);
                Patch->LdsBytesPerPatch = Patch->OffchipBytesPerPatch = 512;
                Patch->Flags = PS4_3D_TESS_DS_TABLE;
                memset(&Patch->Ds.Bindings, PS4_3D_GS_BINDING_UNUSED, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved));
                Patch->Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x200;
                Patch->Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0x300;
                Patch->RingAddress = Addrs.TessRing = Target.GpuMcAddr + 0xA00000;
                CHECK(Ps4WddmValidTessDraw(&Cmd));
                Gfx3d.TessProbePassed = TRUE;
                Gfx3d.TessGsProbePassed = FALSE;
                CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_NOT_SUPPORTED);
                Gfx3d.TessGsProbePassed = TRUE;
            }
            CHECK(Case == GS ? Ps4WddmValidPointGsDraw(&Cmd) : Ps4WddmValidSoDraw(&Cmd));
            CheckScratchDraw(&Cmd, &Addrs, &Slot);
            CheckPsUavDraw(&Cmd, &Addrs, &Slot);
            memset(Shadow, 0, sizeof(Shadow));
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && DrawVertices == 48);

            /* The ring of the ES and the buffers of the stream-output VS are in the table that
             * the shader reads. The copy shader keeps the table of the vertex shader. */
            Table = (const ULONG *)((const UCHAR *)Slot.CpuVa + (Tess ? DsTable : PS4_WDDM_3D_SLOT_VS_TBL_OFF));
            CHECK(Registers[Bank + 4] == (ULONG)(Slot.GpuMcAddr + ((PUCHAR)Table - (PUCHAR)Slot.CpuVa)));
            if (Case != DS_SO)
                CHECK(Table[PS4_3D_VS_SO_DESC_OFFSET / 4] == (ULONG)Addrs.PointGsRing &&
                      Table[PS4_3D_VS_SO_DESC_OFFSET / 4 + 2] == EsGsBytes);
            if (Case == GS_SO)
            {
                Table = (const ULONG *)((const UCHAR *)Slot.CpuVa + PS4_WDDM_3D_SLOT_VS_TBL_OFF);
                CHECK(Registers[0x2C4C + 4] == (ULONG)(Slot.GpuMcAddr + PS4_WDDM_3D_SLOT_VS_TBL_OFF));
            }
            if (Case != GS)
                CHECK(Table[PS4_3D_VS_SO_SLOTS_DESC_OFFSET / 4 + 4] == (ULONG)Addrs.SoBuffers[1] &&
                      Table[PS4_3D_VS_SO_SLOTS_DESC_OFFSET / 4 + 6] == 4096);
            if (!Tess)
            {
                memcpy(Reference, Registers, sizeof(Reference));
                continue;
            }

            for (i = 0; i < RTL_NUMBER_OF(Registers); ++i)
                if (Registers[i] != Reference[i] && !IsTessRegister(i) && !(i >= Bank && i < Bank + 4 + 16))
                {
                    fprintf(stderr, "case %u: register %04x is %08x, not %08x\n", Case, i, Registers[i], Reference[i]);
                    exit(1);
                }
            CHECK(Registers[Bank] == (ULONG)(Addrs.TessDsCode >> 8) && Registers[Bank + 2] == Patch->Ds.PgmRsrc1 &&
                  Registers[Bank + 3] == Patch->Ds.PgmRsrc2);
            CHECK(Registers[Bank + 4 + 6] == (ULONG)Addrs.TessRing && Registers[Bank + 4 + 8] == 254 * 32768 &&
                  Registers[Bank + 4 + 10] == Registers[0x2D0C + 14]); /* Ring and patches of the DS. */
            /* LS, HS and dynamic HS, then ES_STAGE_DS, GS_EN and VS_STAGE_COPY_SHADER, or VS_STAGE_DS. */
            CHECK(Registers[0xA2D5] == (Case == DS_SO ? 0x145 : 0x1AD));
            CHECK(Registers[0xC242] == 9 && Registers[0xA2DB] == (1 | 2 << 5));
            /* PARTIAL_ES_WAVE_ON and PARTIAL_VS_WAVE_ON with a GS. */
            CHECK(Registers[0xA2AA] == (Registers[0x2D0C + 14] - 1 | 1 << 20 | (Case == DS_SO ? 0 : 5 << 16)));
            Patch->Flags |= PS4_3D_TESS_USES_PRIMITIVE_ID;
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
            CHECK(Registers[0xA2AA] == (Registers[0x2D0C + 14] - 1 | 1 << 20 | (Case == DS_SO ? 12 : 13) << 16));
            CHECK(Registers[0xA290] == Reference[0xA290] && !Registers[0xA2A1]);
            /* v3 of the DS is the primitive ID. An ES needs no VGT state for it. */
            Patch->Ds.PgmRsrc1 = 3UL << 24;
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
            CHECK(Registers[0xA2A1] == (Case == DS_SO) &&
                  Registers[0xA290] == (Case == DS_SO ? 1 : Reference[0xA290]));

            if (Case != GS)
            {
                /* A draw without rasterization, with statistics and as the largest one. */
                Cmd.DrawFlags = PS4_3D_DRAW_SO_STATS | PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDIRECT;
                Cmd.IndirectBufferByteSize = 20;
                Cmd.IndexBufferByteSize = 4096;
                Cmd.IndirectBufferAddress = Addrs.Indirect = Target.GpuMcAddr + 0x3100;
                Cmd.IndexBufferAddress = Addrs.Ib = Target.GpuMcAddr + 0x4000;
                Cmd.DstAddress = Addrs.Dst = Target.GpuMcAddr + 0x2000;
                Cmd.GsSo.RasterizedStream = MAXULONG;
                memset(&Cmd.Ps, 0, sizeof(Cmd.Ps));
                Addrs.PsCode = Addrs.Rtv = Cmd.RtvAddress = 0;
                CHECK(Ps4WddmValidSoDraw(&Cmd) && Ps4WddmValidTessDraw(&Cmd));
                CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && LastDraw.Indirect);
            }
        }
    }
    Report("tessellation with geometry and stream output");
    Gfx3d.TessProbePassed = Gfx3d.TessGsProbePassed = FALSE;
}

/* The buffers of stream output (VGT_STRMOUT_*). */
static BOOLEAN IsStreamOutputRegister(ULONG Register)
{
    return (Register >= 0xA2B4 && Register <= 0xA2C3) || Register == 0xA2E5 || Register == 0xA2E6;
}

/* A rasterized draw with stream output takes the rasterizer state of the same draw without it. */
static VOID TestStreamOutputDrawState(VOID)
{
    static const ULONG States[] = {
        0, PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS, PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES,
        PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP, PS4_WDDM_3D_CMD_VERSION_ADJACENCY,
        PS4_WDDM_3D_CMD_VERSION_NO_SAMPLES, PS4_WDDM_3D_CMD_VERSION_EARLY_DEPTH_STENCIL,
        PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER, PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL,
    };
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static ULONG Reference[0x10000];
    PS4_GPU_ALLOC Slot, Target;
    ULONG State, So, i;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(1UL << 20, 4096, &Target) == STATUS_SUCCESS);
    for (State = 0; State < RTL_NUMBER_OF(States); ++State)
        for (So = 0; So < 2; ++So)
        {
            memset(&Cmd, 0, sizeof(Cmd));
            memset(&Addrs, 0, sizeof(Addrs));
            memset(Shadow, 0, sizeof(Shadow));
            Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
            Cmd.Size = sizeof(Cmd);
            Cmd.Op = PS4_3D_OP_DRAW;
            Cmd.Version = (So ? PS4_WDDM_3D_CMD_VERSION_GS_SO : PS4_WDDM_3D_CMD_VERSION) | States[State];
            Cmd.Topology = States[State] == PS4_WDDM_3D_CMD_VERSION_ADJACENCY ? PS4_3D_TOPO_TRILIST_ADJ :
                                                                               PS4_3D_TOPO_TRILIST;
            Cmd.VertexOrIndexCount = 48;
            Cmd.InstanceCount = 1;
            Cmd.CullMode = PS4_3D_CULL_NONE;
            Cmd.ColorWriteMask = 0xF;
            Cmd.RtvFormat = States[State] == PS4_WDDM_3D_CMD_VERSION_NARROW_INTEGER ? PS4_3D_FMT_R8G8B8A8_UINT :
                                                                                      PS4_3D_FMT_R8G8B8A8_UNORM;
            Cmd.RtvWidth = Cmd.RtvHeight = Cmd.DsvWidth = Cmd.DsvHeight = 64;
            Cmd.RtvPitchBytes = Cmd.DsvPitchBytes = 256;
            Cmd.DsvFormat = PS4_3D_FMT_D24_UNORM_S8_UINT;
            Cmd.DrawFlags = PS4_3D_DRAW_DEPTH_ENABLE | PS4_3D_DRAW_DEPTH_WRITE | PS4_3D_DRAW_STENCIL_ENABLE;
            Cmd.DepthFunc = PS4_3D_CMP_LESS;
            Cmd.StencilReadMask = Cmd.StencilWriteMask = 0xFF;
            Cmd.FrontStencil = (PS4_3D_STENCIL_FACE){PS4_3D_CMP_ALWAYS, PS4_3D_STENCIL_OP_KEEP,
                PS4_3D_STENCIL_OP_KEEP, PS4_3D_STENCIL_OP_INCR};
            Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
            Cmd.ViewportMaxDepth = 1.0f;
            Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = 4;
            Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1;
            Cmd.Vs.PgmRsrc2 = So ? 0x1F20 : 0x20;
            Cmd.Ps.PsInputEna = 2;
            Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr;
            Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x100;
            Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0x10000;
            Cmd.DsvAddress = Addrs.Dsv = Target.GpuMcAddr + 0x20000;
            switch (States[State])
            {
                case PS4_WDDM_3D_CMD_VERSION_DEPTH_BIAS:
                    Cmd.DepthBias.Constant = 7;
                    Cmd.DepthBias.Slope = 2.0f;
                    break;
                case PS4_WDDM_3D_CMD_VERSION_VS_DISTANCES:
                    Cmd.Vs.VsDistanceMasks = 0x201;
                    break;
                case PS4_WDDM_3D_CMD_VERSION_WIDE_INTERP:
                    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 32;
                    break;
                case PS4_WDDM_3D_CMD_VERSION_TWO_SIDED_STENCIL:
                    Cmd.BackStencil = Cmd.FrontStencil;
                    Cmd.BackStencil.PassOp = PS4_3D_STENCIL_OP_DECR;
                    break;
            }
            if (So)
            {
                Cmd.GsSo.Targets[0] = (PS4_3D_SO_TARGET){.BufferAddress = Target.GpuMcAddr + 0x80000,
                    .CursorAddress = Target.GpuMcAddr + 0x90000, .BufferBytes = 4096, .StrideBytes = 16, .Enabled = 1};
                Addrs.SoBuffers[0] = Target.GpuMcAddr + 0x80000;
                Addrs.SoCursors[0] = Target.GpuMcAddr + 0x90000;
                CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&Cmd) && Ps4WddmValidSoDraw(&Cmd));
            }
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && DrawVertices == 48);
            if (!So)
            {
                memcpy(Reference, Registers, sizeof(Reference));
                continue;
            }
            for (i = 0xA000; i < 0xA400; ++i)
                if (Registers[i] != Reference[i] && !IsStreamOutputRegister(i))
                {
                    fprintf(stderr, "state %08x: register %04x is %08x, not %08x\n", States[State], i,
                            Registers[i], Reference[i]);
                    exit(1);
                }
            CHECK((Registers[0xA2E5] & 0xF) == 1 && Registers[0xA2E6] == 1); /* Stream 0 and buffer 0. */
        }
    Report("state of rasterized stream output");
}

/* Patches with the parts of other layouts take the state of those layouts without patches,
 * except for the hardware stages of the vertex and the domain shader. */
static VOID TestTessellationLayouts(VOID)
{
    static const ULONG Versions[][2] = {
        {PS4_WDDM_3D_CMD_VERSION_MRT, PS4_WDDM_3D_CMD_VERSION_TESS_MRT},
        {PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS_MRT, PS4_WDDM_3D_CMD_VERSION_TESS_GS_MRT},
        {PS4_WDDM_3D_CMD_VERSION, PS4_WDDM_3D_CMD_VERSION_TESS},
        {PS4_WDDM_3D_CMD_VERSION_DRAW_AUTO, PS4_WDDM_3D_CMD_VERSION_TESS_DRAW_AUTO},
    };
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static PS4_WDDM_3D_MRT Mrt;
    static ULONG Reference[0x10000];
    PS4_GPU_ALLOC Slot, Target;
    ULONG Case, Tess, i, EsGsBytes, GsVsBytes;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(24UL << 20, 4096, &Target) == STATUS_SUCCESS);
    Gfx3d.TessProbePassed = Gfx3d.TessGsProbePassed = TRUE;
    for (Case = 0; Case < RTL_NUMBER_OF(Versions); ++Case)
        for (Tess = 0; Tess < 2; ++Tess)
        {
            BOOLEAN Gs;
            ULONG Bank;

            memset(&Cmd, 0, sizeof(Cmd));
            memset(&Addrs, 0, sizeof(Addrs));
            memset(&Mrt, 0, sizeof(Mrt));
            memset(Shadow, 0, sizeof(Shadow));
            memset(Slot.CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
            Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
            Cmd.Size = sizeof(Cmd);
            Cmd.Op = PS4_3D_OP_DRAW;
            Cmd.Version = Versions[Case][Tess];
            Gs = PS4_WDDM_3D_CMD_HAS_POINT_GS(&Cmd);
            Bank = Gs ? 0x2CC8 : 0x2C48;
            Cmd.Topology = PS4_3D_TOPO_TRILIST;
            Cmd.VertexOrIndexCount = 48;
            Cmd.InstanceCount = 1;
            Cmd.CullMode = PS4_3D_CULL_NONE;
            Cmd.ColorWriteMask = 0xF;
            Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
            Cmd.RtvWidth = Cmd.RtvHeight = 64;
            Cmd.RtvPitchBytes = 256;
            Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
            Cmd.ViewportMaxDepth = 1.0f;
            Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = 4;
            Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1;
            Cmd.Vs.PgmRsrc2 = 0x20;
            Cmd.Ps.PsInputEna = 2;
            Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr;
            Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x100;
            Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0x10000;
            if (Gs)
            {
                PS4_3D_POINT_GS_DRAW *Geometry = &Cmd.PointGs;

                Geometry->Gs.CodeAddress = Addrs.GsCode = Target.GpuMcAddr + 0x400;
                Geometry->GsCopyVs.CodeAddress = Addrs.GsCopyVsCode = Target.GpuMcAddr + 0x500;
                Geometry->RingAddress = Addrs.PointGsRing = Target.GpuMcAddr + 0x100000;
                Geometry->Gs.CodeSizeBytes = Geometry->GsCopyVs.CodeSizeBytes = 4;
                Geometry->Gs.PgmRsrc2 = 8 << 1;
                Geometry->GsCopyVs.PgmRsrc2 = PS4_3D_GS_COPY_VS_USER_SGPRS << 1;
                Geometry->EsItemDwords = Geometry->GsVertexDwords = 8;
                Geometry->MaxVertices = Geometry->InputVertices = 3;
                Geometry->OutputPrimitive = 2;
                Geometry->Instances = 1;
                CHECK(Ps4WddmGeometryGsRingSizes(3, 8, 8, 3, &EsGsBytes, &GsVsBytes, &Geometry->RingBytes));
            }
            if (PS4_WDDM_3D_CMD_HAS_MRT(&Cmd))
            {
                PS4_3D_MRT_DRAW *Targets = Ps4WddmMrtMutable(&Cmd);

                Addrs.Mrt = &Mrt;
                Targets->ExportMask = Mrt.ExportMask = 0x85; /* 0, 2 and 7. */
                for (i = 0; i < 7; ++i)
                    if (Mrt.ExportMask >> (i + 1) & 1)
                    {
                        Mrt.Rtvs[i] = (PS4GPU_MRT_TARGET){Addrs.Rtv + 0x10000ULL * (i + 1),
                            PS4_3D_FMT_R8G8B8A8_UNORM, 64, 64, 256, 1 + i, FALSE};
                        Targets->Rtvs[i].Address = Mrt.Rtvs[i].Address;
                        Targets->Rtvs[i].Format = PS4_3D_FMT_R8G8B8A8_UNORM;
                    }
            }
            if (PS4_WDDM_3D_CMD_HAS_DRAW_AUTO(&Cmd))
            {
                Cmd.VertexOrIndexCount = 0;
                Cmd.Vbs[0] = (PS4_3D_BUFFER_BINDING){.ByteSize = 4096 - 32, .Stride = 16};
                Cmd.Vbs[0].Address = Addrs.Vbs[0] = Target.GpuMcAddr + 0x90020;
                Cmd.DrawAuto.CursorAddress = Addrs.DrawAutoCursor = Target.GpuMcAddr + 0x80000;
                Cmd.DrawAuto.OffsetBytes = 32;
                Cmd.DrawAuto.StrideBytes = 16;
                Cmd.DrawAuto.BufferBytes = 4096;
                *(ULONG *)((UCHAR *)Target.CpuVa + 0x80000) = 32 + 48 * 16;
            }
            if (Tess)
            {
                PS4_3D_TESS_DRAW *Patch = Ps4WddmTessMutable(&Cmd);

                Cmd.Topology = PS4_3D_TOPO_PATCHLIST;
                Patch->Hs.CodeSizeBytes = Patch->Ds.CodeSizeBytes = 4;
                Patch->Hs.PgmRsrc2 = Patch->Ds.PgmRsrc2 = 0xA0;
                Patch->Ds.PgmRsrc1 = 2UL << 24;
                Patch->RingBytes = PS4_GFX7_TESS_RING_BYTES;
                Patch->Config = Ps4WddmTessConfig(2, 1, 3, 3, 3);
                Patch->LdsBytesPerPatch = Patch->OffchipBytesPerPatch = 512;
                Patch->Flags = PS4_3D_TESS_TABLES;
                memset(&Patch->Hs.Bindings, PS4_3D_GS_BINDING_UNUSED, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved));
                memset(&Patch->Ds.Bindings, PS4_3D_GS_BINDING_UNUSED, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved));
                Patch->Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x200;
                Patch->Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0x300;
                Patch->RingAddress = Addrs.TessRing = Target.GpuMcAddr + 0xA00000;
                CHECK(Ps4WddmValidTessDraw(&Cmd));
            }
            CheckScratchDraw(&Cmd, &Addrs, &Slot);
            CheckPsUavDraw(&Cmd, &Addrs, &Slot);
            memset(Shadow, 0, sizeof(Shadow));
            CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS && DrawVertices == 48);
            if (!Tess)
            {
                memcpy(Reference, Registers, sizeof(Reference));
                continue;
            }
            for (i = 0; i < RTL_NUMBER_OF(Registers); ++i)
                if (Registers[i] != Reference[i] && !IsTessRegister(i) && !(i >= Bank && i < Bank + 4 + 16))
                {
                    fprintf(stderr, "layout %u: register %04x is %08x, not %08x\n", Cmd.Version, i, Registers[i],
                            Reference[i]);
                    exit(1);
                }
            CHECK(Registers[Bank] == (ULONG)(Addrs.TessDsCode >> 8));
            CHECK(Registers[0x2D48] == (ULONG)(Addrs.VsCode >> 8) && Registers[0x2D08] == (ULONG)(Addrs.TessHsCode >> 8));
            CHECK(Registers[0xA2D5] == (Gs ? 0x1AD : 0x145) && Registers[0xC242] == 9);
            if (Addrs.Mrt)
            {
                CHECK(Registers[mmCB_TARGET_MASK] == 0x7000020F && Registers[mmCB_TARGET_MASK + 1] == 0xF0000F0F);
                /* A record without targets behind the first may not get them, nor the reverse. */
                Addrs.Mrt = NULL;
                CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);
            }
        }
    Gfx3d.TessProbePassed = Gfx3d.TessGsProbePassed = FALSE;
    CHECK(NoTargetDraws >= 2);
    Report("tessellation with other layouts");
}

enum { TESS_NEAR = 18, TESS_FAR, TESS_CB, TESS_RESOURCES = TESS_CB + 5, TESS_RESOURCE_DWORDS = 256 };
static const UCHAR TessCbRegisters[] = {0, 1, 4, 5, 13}, TessSamplerRegisters[] = {0, 4, 15};

/* The content of a resource: every DWORD differs from those of the others. */
static float TessResourceValue(ULONG Stage, ULONG Resource, ULONG Dword)
{
    return (float)((Stage * TESS_RESOURCES + Resource) * TESS_RESOURCE_DWORDS + Dword);
}

static ULONG TessIndex(ULONG Stage) { return Stage + 1; }

/* Resource, or a register that names none. */
static ULONG TessSrvResource(ULONG Register)
{
    return Register == 127 ? TESS_FAR : Register <= TESS_NEAR ? Register : MAXULONG;
}

static VOID CheckTessResults(ULONG Stage, const TESS_RESOURCES_OUTPUT *Output)
{
    const ULONG Index = TessIndex(Stage);
    ULONG i, c;

    for (i = 0; i < TESS_RESOURCES_RESULTS; ++i)
        for (c = 0; c < 4; ++c)
        {
            static const ULONG Dimensions[] = {4, 2, 1, 32};
            const float Expected =
                i < 16 ? TessResourceValue(Stage, i, Index * 4 + c) :
                i == 16 ? TessResourceValue(Stage, TESS_CB, c) :
                i == 17 ? TessResourceValue(Stage, TESS_CB + 1, (Index + 1) * 4 + c) :
                i == 18 ? TessResourceValue(Stage, TESS_CB + 2, c) :
                i == 19 ? TessResourceValue(Stage, TESS_CB + 3, 4 + c) :
                i == 20 ? TessResourceValue(Stage, TESS_CB + 4, c) :
                i == 21 ? TessResourceValue(Stage, 16, (Index + 1) * 4 + c) :
                i == 22 ? TessResourceValue(Stage, 17, 4 + c) :
                i == 23 ? TessResourceValue(Stage, TESS_NEAR, 3 * 4 + c) :
                i == 24 ? TessResourceValue(Stage, TESS_NEAR, 1 * 4 + c) :
                i == 25 ? TessResourceValue(Stage, TESS_FAR, 64 + 1 * 4 + c) :
                i == 26 ? TessResourceValue(Stage, TESS_FAR, 64 + Index * 4 + c) : (float)Dimensions[c];

            if (Output->Data[Stage][i][c] != Expected)
            {
                fprintf(stderr, "%s result %u.%u is %g, expected %g\n", Stage ? "DS" : "HS", i, c,
                        Output->Data[Stage][i][c], Expected);
                exit(1);
            }
        }
}

/* Compiled shaders, the record of a draw and the memory that the builder leaves behind:
 * the programs run on the user SGPRs from the command stream. */
static VOID TestTessellationResources(VOID)
{
    enum { DataBytes = 2 * TESS_RESOURCES * TESS_RESOURCE_DWORDS * 4, RingOffset = 0x100000 };
    static const UCHAR CbPool[2][5] = {{2, 16, 6, 19, 13}, {27, 0, 23, 9, 14}};
    static const UCHAR SamplerPool[2][3] = {{3, 17, 12}, {31, 0, 20}};
    static ULONGLONG Record[(sizeof(PS4_WDDM_3D_CMD) + 8192) / 8];
    static UCHAR Commands[PS4_WDDM_GFX_IB_SLOT_SIZE - PS4_3D_TESS_TBL_END];
    static PS4_WDDM_3D_ADDRS Addrs;
    static TESS_RESOURCES_OUTPUT Output;
    PS4_WDDM_3D_CMD *Cmd = (PS4_WDDM_3D_CMD *)Record;
    PS4_3D_EXT_HEADER *Header = (PS4_3D_EXT_HEADER *)(Cmd + 1);
    const PS4_3D_EXT_SECTION *Section;
    TESS_RESOURCES_STAGE Stages[2];
    TESS_RESOURCES_MEMORY Memory[2];
    PS4_GPU_ALLOC Slot, Target;
    ULONG Stage, i, Dword, Pool = 0, Slots[2] = {0};
    float *Data;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(16UL << 20, 4096, &Target) == STATUS_SUCCESS);
    Data = Target.CpuVa;
    for (Stage = 0; Stage < 2; ++Stage)
        for (i = 0; i < TESS_RESOURCES; ++i)
            for (Dword = 0; Dword < TESS_RESOURCE_DWORDS; ++Dword)
                Data[(Stage * TESS_RESOURCES + i) * TESS_RESOURCE_DWORDS + Dword] = TessResourceValue(Stage, i, Dword);

    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd) + sizeof(*Header);
    Cmd->Op = PS4_3D_OP_DRAW;
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    Cmd->DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd->Topology = PS4_3D_TOPO_PATCHLIST;
    Cmd->VertexOrIndexCount = 4;
    Cmd->InstanceCount = 1;
    Cmd->CullMode = PS4_3D_CULL_NONE;
    Cmd->ColorWriteMask = 0xF;
    Cmd->RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd->RtvWidth = Cmd->RtvHeight = 64;
    Cmd->RtvPitchBytes = 256;
    Cmd->ViewportWidth = Cmd->ViewportHeight = 64.0f;
    Cmd->ViewportMaxDepth = 1.0f;
    Cmd->ScissorRight = Cmd->ScissorBottom = 64;
    Cmd->Vs.CodeSizeBytes = Cmd->Ps.CodeSizeBytes = 4;
    Cmd->Vs.ParamCount = Cmd->Ps.ParamCount = 1;
    Cmd->Ps.PsInputEna = 2;
    Cmd->Vs.PgmRsrc2 = 0x20;
    Cmd->Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Cmd->Tess.Config = Ps4WddmTessConfig(3, 1, 3, 4, 4);
    Cmd->Tess.Flags = PS4_3D_TESS_TABLES;
    CHECK(!TessResourcesCompile(FALSE, Stages, &Cmd->Tess.LdsBytesPerPatch, &Cmd->Tess.OffchipBytesPerPatch));
    Cmd->Tess.Hs.PgmRsrc1 = Stages[0].Rsrc1;
    Cmd->Tess.Hs.PgmRsrc2 = Stages[0].Rsrc2;
    Cmd->Tess.Hs.CodeSizeBytes = Stages[0].Bytes;
    Cmd->Tess.Ds.PgmRsrc1 = Stages[1].Rsrc1;
    Cmd->Tess.Ds.PgmRsrc2 = Stages[1].Rsrc2;
    Cmd->Tess.Ds.CodeSizeBytes = Stages[1].Bytes;
    Cmd->Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr + 0x80000;
    Cmd->Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x81000;
    Cmd->Tess.Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x90000;
    Cmd->Tess.Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0xA0000;
    Cmd->Tess.RingAddress = Addrs.TessRing = Target.GpuMcAddr + RingOffset;
    Cmd->RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0xC0000;

    Header->Magic = PS4_3D_EXT_MAGIC;
    for (Stage = 0; Stage < 2; ++Stage)
    {
        const ULONGLONG Base = Target.GpuMcAddr + Stage * TESS_RESOURCES * TESS_RESOURCE_DWORDS * 4;
        PS4_3D_GS_BINDING_MAP *Map = Stage ? &Cmd->Tess.Ds.Bindings : &Cmd->Tess.Hs.Bindings;
        ULONG k;

        RtlFillMemory(Map, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved), PS4_3D_GS_BINDING_UNUSED);
        ((PULONG)Data)[(Stage * TESS_RESOURCES + TESS_CB) * TESS_RESOURCE_DWORDS + 4] = TessIndex(Stage);
        for (i = 0; i < TESS_RESOURCES_CBS; ++i)
            for (k = 0; k < RTL_NUMBER_OF(TessCbRegisters); ++k)
                if (Stages[Stage].Cbs[i] == TessCbRegisters[k])
                {
                    const ULONG Entry = CbPool[Stage][k];
                    const ULONGLONG Mc = Base + (TESS_CB + k) * TESS_RESOURCE_DWORDS * 4;

                    Map->Cbs[i] = Entry;
                    if (Entry < PS4_3D_MAX_VS_CBS)
                    {
                        Cmd->VsCbs[Entry].Address = Addrs.VsCbs[Entry] = Mc;
                        Cmd->VsCbs[Entry].ByteSize = 64;
                    }
                    else
                    {
                        Cmd->PsCbs[Entry - PS4_3D_MAX_VS_CBS].Address = Addrs.PsCbs[Entry - PS4_3D_MAX_VS_CBS] = Mc;
                        Cmd->PsCbs[Entry - PS4_3D_MAX_VS_CBS].ByteSize = 64;
                    }
                    ++Slots[Stage];
                }
        for (i = 0; i < TESS_RESOURCES_SAMPLERS; ++i)
            for (k = 0; k < RTL_NUMBER_OF(TessSamplerRegisters); ++k)
                if (Stages[Stage].Samplers[i] == TessSamplerRegisters[k])
                {
                    const ULONG Entry = SamplerPool[Stage][k];
                    PS4_3D_SAMPLER_DESC *Sampler = Entry < PS4_3D_MAX_PS_SAMPLERS ?
                        &Cmd->VsSamplers[Entry] : &Cmd->PsSamplers[Entry - PS4_3D_MAX_PS_SAMPLERS];

                    Map->Samplers[i] = Entry;
                    Sampler->AddressU = Sampler->AddressV = Sampler->AddressW = k ? PS4_3D_ADDR_WRAP : PS4_3D_ADDR_CLAMP;
                    ++Slots[Stage];
                }
        /* Half of the first 16 slots take an entry of the record, the others a section. */
        for (i = 0; i < TESS_RESOURCES_SRVS; ++i)
        {
            const ULONG Resource = TessSrvResource(Stages[Stage].Srvs[i]);
            PS4_3D_SRV_BINDING Srv = {0};

            if (Resource == MAXULONG)
                continue;
            Srv.Address = Base + Resource * TESS_RESOURCE_DWORDS * 4;
            Srv.Format = PS4_3D_FMT_R32G32B32A32_FLOAT;
            Srv.Width = Resource == 17 ? 128 : 32;
            Srv.Height = Srv.DepthOrArray = Srv.MipLevels = 1;
            Srv.PitchBytes = Resource == 17 ? 4 : 16;
            Srv.ByteSize = 512;
            Srv.Flags = PS4_3D_SRV_FLAG_BUFFER | (Resource < 16 ? PS4_3D_SRV_FLAG_TYPED_BUFFER : 0);
            if (Resource >= TESS_NEAR)
            {
                Srv.Width = 4;
                Srv.Height = 2;
                Srv.PitchBytes = 256;
                Srv.Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_2D);
            }
            ++Slots[Stage];
            if (i < PS4_3D_MAX_PS_SRVS && (i & 1) == Stage)
            {
                Map->Srvs[i] = Pool;
                Cmd->PsSrvs[Pool] = Srv;
                Addrs.PsSrvs[Pool++] = Srv.Address;
            }
            else
            {
                PS4_3D_EXT_SECTION *New = (PS4_3D_EXT_SECTION *)((PUCHAR)Cmd + Cmd->Size);

                New->Stage = Stage ? PS4_3D_EXT_STAGE_DS : PS4_3D_EXT_STAGE_HS;
                New->FirstSlot = i;
                New->Count = 1;
                *(PS4_3D_SRV_BINDING *)(New + 1) = Srv;
                Cmd->Size += sizeof(*New) + sizeof(Srv);
                ++Header->SectionCount;
            }
        }
    }
    CHECK(Slots[0] == 28 && Slots[1] == 28 && Pool == 16);
    CHECK(Ps4WddmRecordSize(Cmd, sizeof(Record)) == Cmd->Size && Ps4WddmValidExtLayout(Cmd));
    CHECK(Ps4WddmValidTessDraw(Cmd));

    Gfx3d.TessProbePassed = TRUE;
    memset(Slot.CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CheckTessState(Cmd, &Addrs, Registers[0x2D0C + 14]);
    memcpy(Commands, (PUCHAR)Slot.CpuVa + PS4_3D_TESS_TBL_END, sizeof(Commands));
    /* What Ps4WddmBuildExtSrvTables does after the builder. */
    Ps4Gfx3dResetExtSrvTables(Cmd, Slot.CpuVa);
    for (Section = Ps4WddmFirstExtSection(Cmd); Section; Section = Ps4WddmNextExtSection(Cmd, Section))
        CHECK(Ps4Gfx3dWriteExtSrv(&Gfx3d, Cmd, Section->Stage, Section->FirstSlot, Ps4WddmExtSrvs(Section),
                                  Ps4WddmExtSrvs(Section)->Address, FALSE, Slot.CpuVa));
    CHECK(!memcmp(Commands, (PUCHAR)Slot.CpuVa + PS4_3D_TESS_TBL_END, sizeof(Commands)));

    Memory[0] = (TESS_RESOURCES_MEMORY){Slot.GpuMcAddr, Slot.CpuVa, PS4_WDDM_GFX_IB_SLOT_SIZE};
    Memory[1] = (TESS_RESOURCES_MEMORY){Target.GpuMcAddr, Target.CpuVa, 16UL << 20};
    CHECK(!TessResourcesRun(&Registers[0x2D0C], &Registers[0x2C4C], Memory, 2, 32768, &Output));
    CheckTessResults(0, &Output);
    CheckTessResults(1, &Output);
    CHECK(Output.Edge == TessResourceValue(0, TESS_CB + 3, 0) && Output.Inside == TessResourceValue(0, TESS_CB + 1, 0));
    for (i = 0; i < 4; ++i)
    {
        CHECK(Output.Table[i] == TessResourceValue(0, 15, i) + TessResourceValue(0, TESS_CB + 4, i));
        CHECK(Output.Position[i] == Output.Data[0][TessIndex(1)][i] + Output.Table[i]);
    }

    /* A stage without a table keeps zeroes for b0 and a valid table address. */
    Cmd->Size = sizeof(*Cmd);
    Cmd->Tess.Flags = PS4_3D_TESS_HS_TABLE;
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER); /* Ds.Bindings has to be zero. */
    memset(&Cmd->Tess.Ds.Bindings, 0, sizeof(Cmd->Tess.Ds.Bindings));
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CHECK(Registers[0x2C4C] == (ULONG)Slot.GpuMcAddr && !Registers[0x2C4E] && !Registers[0x2C50] && Registers[0x2D10]);
    Cmd->Tess.Flags = 0;
    memset(&Cmd->Tess.Hs.Bindings, 0, sizeof(Cmd->Tess.Hs.Bindings));
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS && !Registers[0x2D0E] && !Registers[0x2D10]);
    Gfx3d.TessProbePassed = FALSE;
    Report("tessellation resources");
}

enum { VOLUME_WIDTH = 8, VOLUME_HEIGHT = 4, VOLUME_DEPTH = 4, VOLUME_MIPS = 4, VOLUME_PITCH = 1024 };

static float VolumeValue(ULONG Volume, ULONG Mip, ULONG X, ULONG Y, ULONG Z, ULONG Component)
{
    return (float)((((((Volume + 1) * 8 + Mip) * 8 + Z) * 8 + Y) * 8 + X) * 4 + Component);
}

/* The HS and DS load from every mip of a volume, through the tables that the builder leaves behind. */
static VOID TestTessellationVolumes(VOID)
{
    /* Entries of the record for Values, Volume and OtherVolume. A VS or PS has no mips past entry 7. */
    static const UCHAR Entries[] = {4, 2, 11}, Registers3d[] = {0, 19, 20};
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    static TESS_RESOURCES_OUTPUT Output;
    TESS_RESOURCES_STAGE Stages[2];
    TESS_RESOURCES_MEMORY Memory[2];
    PS4_GPU_ALLOC Slot, Target;
    ULONG Volume, Mip, X, Y, Z, i, k, Stage, Found = 0;
    static const ULONG RingOffset = 0x100000, VolumeOffset = 0x200000;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(16UL << 20, 4096, &Target) == STATUS_SUCCESS);
    for (Volume = 0; Volume < 2; ++Volume)
    {
        PUCHAR Level = (PUCHAR)Target.CpuVa + (Volume + 2) * 0x100000;

        for (Mip = 0; Mip < VOLUME_MIPS; ++Mip)
        {
            const ULONG Height = max(VOLUME_HEIGHT >> Mip, 1), Depth = max(VOLUME_DEPTH >> Mip, 1);

            for (Z = 0; Z < Depth; ++Z)
                for (Y = 0; Y < Height; ++Y)
                    for (X = 0; X < max(VOLUME_WIDTH >> Mip, 1); ++X)
                        for (k = 0; k < 4; ++k)
                            ((float *)(Level + (Z * Height + Y) * VOLUME_PITCH))[X * 4 + k] =
                                VolumeValue(Volume, Mip, X, Y, Z, k);
            Level += VOLUME_PITCH * Height * Depth;
        }
    }
    for (k = 0; k < 4; ++k)
        ((float *)Target.CpuVa)[k] = 0.25f;

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE;
    Cmd.Topology = PS4_3D_TOPO_PATCHLIST;
    Cmd.VertexOrIndexCount = 4;
    Cmd.InstanceCount = 1;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.ColorWriteMask = 0xF;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 64;
    Cmd.RtvPitchBytes = 256;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ScissorRight = Cmd.ScissorBottom = 64;
    Cmd.Vs.CodeSizeBytes = Cmd.Ps.CodeSizeBytes = 4;
    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1;
    Cmd.Ps.PsInputEna = 2;
    Cmd.Vs.PgmRsrc2 = 0x20;
    Cmd.Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Cmd.Tess.Config = Ps4WddmTessConfig(3, 1, 3, 4, 4);
    Cmd.Tess.Flags = PS4_3D_TESS_TABLES | PS4_3D_TESS_VOLUME_MIPS;
    CHECK(!TessResourcesCompile(TRUE, Stages, &Cmd.Tess.LdsBytesPerPatch, &Cmd.Tess.OffchipBytesPerPatch));
    Cmd.Tess.Hs.PgmRsrc1 = Stages[0].Rsrc1;
    Cmd.Tess.Hs.PgmRsrc2 = Stages[0].Rsrc2;
    Cmd.Tess.Hs.CodeSizeBytes = Stages[0].Bytes;
    Cmd.Tess.Ds.PgmRsrc1 = Stages[1].Rsrc1;
    Cmd.Tess.Ds.PgmRsrc2 = Stages[1].Rsrc2;
    Cmd.Tess.Ds.CodeSizeBytes = Stages[1].Bytes;
    Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr + 0x80000;
    Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x81000;
    Cmd.Tess.Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x90000;
    Cmd.Tess.Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0xA0000;
    Cmd.Tess.RingAddress = Addrs.TessRing = Target.GpuMcAddr + RingOffset;
    Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0xC0000;

    Cmd.PsSrvs[Entries[0]] = (PS4_3D_SRV_BINDING){
        .Address = Target.GpuMcAddr, .Format = PS4_3D_FMT_R32G32B32A32_FLOAT, .Width = 1, .Height = 1,
        .DepthOrArray = 1, .MipLevels = 1, .PitchBytes = 16, .ByteSize = 16,
        .Flags = PS4_3D_SRV_FLAG_BUFFER | PS4_3D_SRV_FLAG_TYPED_BUFFER};
    for (Volume = 0; Volume < 2; ++Volume)
        Cmd.PsSrvs[Entries[Volume + 1]] = (PS4_3D_SRV_BINDING){
            .Address = Target.GpuMcAddr + VolumeOffset + Volume * 0x100000, .Format = PS4_3D_FMT_R32G32B32A32_FLOAT,
            .Width = VOLUME_WIDTH, .Height = VOLUME_HEIGHT, .DepthOrArray = VOLUME_DEPTH, .MipLevels = VOLUME_MIPS,
            .PitchBytes = VOLUME_PITCH, .Flags = PS4_3D_SRV_FLAG_SET_DIM(PS4_3D_SRV_DIM_3D)};
    for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
        Addrs.PsSrvs[i] = Cmd.PsSrvs[i].Address;
    for (Stage = 0; Stage < 2; ++Stage)
    {
        PS4_3D_GS_BINDING_MAP *Map = Stage ? &Cmd.Tess.Ds.Bindings : &Cmd.Tess.Hs.Bindings;

        RtlFillMemory(Map, FIELD_OFFSET(PS4_3D_GS_BINDING_MAP, Reserved), PS4_3D_GS_BINDING_UNUSED);
        for (i = 0; i < PS4_3D_MAX_PS_SRVS; ++i)
            for (k = 0; k < RTL_NUMBER_OF(Entries); ++k)
                if (Stages[Stage].Srvs[i] == Registers3d[k])
                {
                    Map->Srvs[i] = Entries[k];
                    ++Found;
                }
    }
    CHECK(Found == 6 && Ps4WddmValidTessDraw(&Cmd) && PS4_WDDM_3D_CMD_HAS_VOLUME_MIPS(&Cmd));

    Gfx3d.TessProbePassed = TRUE;
    memset(Slot.CpuVa, 0xCC, PS4_WDDM_GFX_IB_SLOT_SIZE);
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CheckTessState(&Cmd, &Addrs, Registers[0x2D0C + 14]);
    Memory[0] = (TESS_RESOURCES_MEMORY){Slot.GpuMcAddr, Slot.CpuVa, PS4_WDDM_GFX_IB_SLOT_SIZE};
    Memory[1] = (TESS_RESOURCES_MEMORY){Target.GpuMcAddr, Target.CpuVa, 16UL << 20};
    CHECK(!TessResourcesRun(&Registers[0x2D0C], &Registers[0x2C4C], Memory, 2, 32768, &Output));
    for (k = 0; k < 4; ++k)
    {
        /* Of control point 3. */
        CHECK(Output.Data[0][0][k] == VolumeValue(0, 3, 0, 0, 0, k) + 0.25f);
        CHECK(Output.Data[0][1][k] == VolumeValue(1, 0, 3, 2, 3, k));
        CHECK(Output.Data[0][2][k] == 0.0f);
        CHECK(Output.Table[k] == VolumeValue(1, 1, 3, 1, 1, k));
        CHECK(Output.Data[1][0][k] == VolumeValue(1, 2, 1, 0, 0, k) + 0.25f);
        CHECK(Output.Data[1][1][k] == VolumeValue(0, 1, 1, 1, 1, k));
        CHECK(Output.Data[1][2][k] == VolumeValue(0, 0, 5, 3, 2, k));
        CHECK(Output.Position[k] == Output.Data[0][1][k] + Output.Table[k]);
    }

    /* A volume whose mips do not follow each other cannot have a table. */
    Cmd.PsSrvs[Entries[2]].PitchBytes = 2 * VOLUME_PITCH;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);
    Gfx3d.TessProbePassed = FALSE;
    Report("tessellation volumes");
}

enum { DRAW_INDICES = 0x4000, DRAW_ARGUMENTS = 0x8000, DRAW_STRIDE = 16 };

/* What the elements of slot Slot hold for row Row. */
static float DrawValue(ULONG Slot, ULONG Row, ULONG Component)
{
    return (float)(Slot * 1000 + Row * 2 + Component);
}

typedef struct _TESS_DRAW_CASE
{
    const char *Name;
    ULONG Flags, Count, Instances, Start, StartInstance;
    LONG BaseVertex;
    BOOLEAN PrimitiveId;
} TESS_DRAW_CASE;

/* The draw packet, the LS user SGPRs and the LS program give every control point its
 * vertex and instance data and system values, as the input assembler of D3D11 does. */
static VOID TestTessellationInstances(VOID)
{
    enum { INDEXED = PS4_3D_DRAW_INDEXED, WIDE = PS4_3D_DRAW_INDEXED | PS4_3D_DRAW_INDEX_32BIT,
           INDIRECT = PS4_3D_DRAW_INDIRECT };
    static const TESS_DRAW_CASE Cases[] = {
        {"direct", 0, 16, 1, 5, 0, 0, FALSE},
        {"instanced", 0, 12, 5, 3, 7, 0, TRUE},
        {"many small instances", 0, 4, 40, 0, 0, 0, FALSE},
        {"indexed", INDEXED, 16, 1, 6, 0, 9, FALSE},
        {"indexed instances", INDEXED, 80, 3, 2, 4, -3, TRUE},
        {"32-bit indices", WIDE, 20, 2, 1, 1, -65500, FALSE},
        {"indirect", INDIRECT, 12, 5, 3, 7, 0, TRUE},
        {"indirect with an incomplete patch", INDIRECT, 15, 3, 1, 0, 0, FALSE},
        {"indexed indirect", INDEXED | INDIRECT, 16, 4, 6, 2, 9, TRUE},
        {"32-bit indexed indirect", WIDE | INDIRECT, 18, 2, 3, 5, -65500, FALSE},
    };
    static PS4_WDDM_3D_CMD Cmd;
    static PS4_WDDM_3D_ADDRS Addrs;
    TESS_RESOURCES_STAGE Ls;
    TESS_RESOURCES_MEMORY Memory[2];
    PS4_GPU_ALLOC Slot, Target;
    ULONG c, i, k, Instance;
    PUCHAR Data;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(16UL << 20, 4096, &Target) == STATUS_SUCCESS);
    Data = (PUCHAR)Target.CpuVa;
    for (k = 0; k < 3; ++k)
        for (i = 0; i < 256; ++i)
        {
            float *Row = (float *)(Data + k * 0x1000 + i * DRAW_STRIDE);

            Row[0] = DrawValue(k, i, 0);
            Row[1] = DrawValue(k, i, 1);
        }

    Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd.Size = sizeof(Cmd);
    Cmd.Op = PS4_3D_OP_DRAW;
    Cmd.Version = PS4_WDDM_3D_CMD_VERSION_TESS;
    Cmd.Topology = PS4_3D_TOPO_PATCHLIST;
    Cmd.CullMode = PS4_3D_CULL_NONE;
    Cmd.ColorWriteMask = 0xF;
    Cmd.RtvFormat = PS4_3D_FMT_R8G8B8A8_UNORM;
    Cmd.RtvWidth = Cmd.RtvHeight = 64;
    Cmd.RtvPitchBytes = 256;
    Cmd.ViewportWidth = Cmd.ViewportHeight = 64.0f;
    Cmd.ViewportMaxDepth = 1.0f;
    Cmd.ScissorRight = Cmd.ScissorBottom = 64;
    CHECK(!TessDrawCompile(&Ls, &Cmd.Tess.LdsBytesPerPatch));
    CHECK((Ls.Rsrc1 >> 24 & 3) == 3); /* v3 is the instance ID. */
    Cmd.Vs.PgmRsrc1 = Ls.Rsrc1;
    Cmd.Vs.PgmRsrc2 = Ls.Rsrc2;
    Cmd.Vs.CodeSizeBytes = Ls.Bytes;
    Cmd.Ps.CodeSizeBytes = Cmd.Tess.Hs.CodeSizeBytes = Cmd.Tess.Ds.CodeSizeBytes = 4;
    Cmd.Vs.ParamCount = Cmd.Ps.ParamCount = 1;
    Cmd.Ps.PsInputEna = 2;
    Cmd.Tess.Hs.PgmRsrc2 = Cmd.Tess.Ds.PgmRsrc2 = 0xA0;
    Cmd.Tess.Ds.PgmRsrc1 = 2UL << 24;
    Cmd.Tess.RingBytes = PS4_GFX7_TESS_RING_BYTES;
    Cmd.Tess.Config = Ps4WddmTessConfig(1, 1, 2, TESS_DRAW_POINTS, 4);
    Cmd.Tess.OffchipBytesPerPatch = 160;
    Cmd.Vs.CodeAddress = Addrs.VsCode = Target.GpuMcAddr + 0x80000;
    Cmd.Ps.CodeAddress = Addrs.PsCode = Target.GpuMcAddr + 0x81000;
    Cmd.Tess.Hs.CodeAddress = Addrs.TessHsCode = Target.GpuMcAddr + 0x90000;
    Cmd.Tess.Ds.CodeAddress = Addrs.TessDsCode = Target.GpuMcAddr + 0xA0000;
    Cmd.Tess.RingAddress = Addrs.TessRing = Target.GpuMcAddr + 0x200000;
    Cmd.RtvAddress = Addrs.Rtv = Target.GpuMcAddr + 0xC0000;
    for (k = 0; k < 3; ++k)
    {
        Cmd.Vbs[k].Address = Addrs.Vbs[k] = Target.GpuMcAddr + k * 0x1000;
        Cmd.Vbs[k].ByteSize = 256 * DRAW_STRIDE;
        Cmd.Vbs[k].Stride = DRAW_STRIDE;
    }
    Memory[0] = (TESS_RESOURCES_MEMORY){Slot.GpuMcAddr, Slot.CpuVa, PS4_WDDM_GFX_IB_SLOT_SIZE};
    Memory[1] = (TESS_RESOURCES_MEMORY){Target.GpuMcAddr, Target.CpuVa, 16UL << 20};
    Gfx3d.TessProbePassed = TRUE;

    for (c = 0; c < RTL_NUMBER_OF(Cases); ++c)
    {
        const TESS_DRAW_CASE *Case = &Cases[c];
        const BOOLEAN Indexed = (Case->Flags & INDEXED) != 0, Indirect = (Case->Flags & INDIRECT) != 0;
        const ULONG Whole = Case->Count - Case->Count % TESS_DRAW_POINTS;
        ULONG *const Arguments = (ULONG *)(Data + DRAW_ARGUMENTS);
        /* Row Case->Start of the index buffer starts the draw; the indices run backwards.
         * 65535 and 65536 are vertices like the others. */
        const ULONG IndexBias = Case->Flags & PS4_3D_DRAW_INDEX_32BIT ? 65520 : 50;

        for (i = 0; i < 256; ++i)
        {
            const ULONG Index = IndexBias + (i * 13 & 63);

            if (Case->Flags & PS4_3D_DRAW_INDEX_32BIT)
                ((ULONG *)(Data + DRAW_INDICES))[i] = Index;
            else
                ((USHORT *)(Data + DRAW_INDICES))[i] = (USHORT)Index;
        }
        Cmd.DrawFlags = PS4_3D_DRAW_SCISSOR_ENABLE | PS4_3D_DRAW_VS_INSTANCED | Case->Flags;
        Cmd.Tess.Flags = Case->PrimitiveId ? PS4_3D_TESS_USES_PRIMITIVE_ID : 0;
        Cmd.VertexOrIndexCount = Indirect ? 0 : Case->Count;
        Cmd.InstanceCount = Indirect ? 0 : Case->Instances;
        Cmd.StartVertexOrIndex = Indirect ? 0 : Case->Start;
        Cmd.StartInstanceLocation = Indirect ? 0 : Case->StartInstance;
        Cmd.BaseVertexLocation = Indirect ? 0 : Case->BaseVertex;
        Cmd.IndexBufferByteSize = Indexed ? 1024 : 0;
        Cmd.IndexBufferAddress = Addrs.Ib = Indexed ? Target.GpuMcAddr + DRAW_INDICES : 0;
        Cmd.IndirectBufferByteSize = !Indirect ? 0 : Indexed ? 20 : 16;
        Cmd.IndirectBufferAddress = Addrs.Indirect = Indirect ? Target.GpuMcAddr + DRAW_ARGUMENTS : 0;
        /* The D3D11 argument layouts. */
        Arguments[0] = Case->Count;
        Arguments[1] = Case->Instances;
        Arguments[2] = Case->Start;
        Arguments[3] = Indexed ? (ULONG)Case->BaseVertex : Case->StartInstance;
        Arguments[4] = Indexed ? Case->StartInstance : 0xDEADBEEF;
        CHECK(Ps4WddmValidTessDraw(&Cmd));
        CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
        CheckTessState(&Cmd, &Addrs, 16);
        CHECK((Registers[0x2D4A] >> 24 & 3) == 3);
        CHECK(LastDraw.Indexed == Indexed && LastDraw.Indirect == Indirect && LastDraw.Count == Case->Count &&
              LastDraw.Instances == Case->Instances);

        for (Instance = 0; Instance < LastDraw.Instances; ++Instance)
        {
            ULONG First;

            for (First = 0; First < Whole; First += TESS_DRAW_LANES)
            {
                TESS_DRAW_VERTEX Vertices[TESS_DRAW_LANES] = {{0}};
                const ULONG Count = min(Whole - First, TESS_DRAW_LANES);

                for (i = 0; i < Count; ++i)
                {
                    Vertices[i].VertexId = First + i;
                    Vertices[i].InstanceId = Instance;
                    if (Indexed)
                    {
                        const ULONG Position = LastDraw.FirstIndex + First + i;

                        CHECK(Position < LastDraw.MaxIndices);
                        Vertices[i].VertexId = LastDraw.IndexBytes == 4 ?
                            *(ULONG *)FromMc(LastDraw.IndexMc + Position * 4, 4) :
                            *(USHORT *)FromMc(LastDraw.IndexMc + Position * 2, 2);
                    }
                }
                CHECK(!TessDrawRun(&Registers[0x2D4C], Memory, 2, Vertices, Count));
                for (i = 0; i < Count; ++i)
                {
                    const ULONG Index = Indexed ? IndexBias + ((Case->Start + First + i) * 13 & 63) : First + i;
                    const ULONG Row = Indexed ? Index + Case->BaseVertex : Index + Case->Start;
                    const float Expected[2][4] = {
                        {DrawValue(0, Row, 0), DrawValue(0, Row, 1), DrawValue(1, Case->StartInstance + Instance, 0),
                         DrawValue(1, Case->StartInstance + Instance, 1)},
                        {DrawValue(2, Case->StartInstance + Instance / 2, 0),
                         DrawValue(2, Case->StartInstance + Instance / 2, 1), (float)Index, (float)Instance}};

                    if (memcmp(Vertices[i].Outputs, Expected, sizeof(Expected)))
                    {
                        fprintf(stderr, "%s: instance %u, vertex %u: %g %g %g %g, %g %g %g %g\n", Case->Name, Instance,
                                First + i, Vertices[i].Outputs[0][0], Vertices[i].Outputs[0][1],
                                Vertices[i].Outputs[0][2], Vertices[i].Outputs[0][3], Vertices[i].Outputs[1][0],
                                Vertices[i].Outputs[1][1], Vertices[i].Outputs[1][2], Vertices[i].Outputs[1][3]);
                        exit(1);
                    }
                }
            }
        }
    }
    Addrs.Indirect += 2;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);
    Addrs.Indirect = 0;
    CHECK(BuildDraw(&Cmd, &Addrs, &Slot) == STATUS_INVALID_PARAMETER);
    Gfx3d.TessProbePassed = FALSE;
    Report("tessellation instances");
}

/* The ring of a dispatch is in its own register and in the table of the compute shader. */
/* A plain model of the CB, of the copy engine and of the read and resolve shaders. Its sample
 * order is not that of the hardware, but the probe must not depend on that. */
static BOOLEAN MsaaIntegerRounds;
static BOOLEAN MsaaSwapsRedBlue;

static double MsaaDecode(ULONG Raw, ULONG Bits, ULONG Number, ULONG Channel)
{
    const LONG Signed = (LONG)(Raw << (32 - Bits)) >> (32 - Bits);
    double Value;

    if (Number == CIK_IMG_NUM_FORMAT_SNORM)
        return max(-1.0, (double)Signed / ((1 << (Bits - 1)) - 1));
    if (Number == CIK_IMG_NUM_FORMAT_UINT)
        return Raw;
    if (Number == CIK_IMG_NUM_FORMAT_SINT)
        return Signed;
    Value = (double)Raw / ((1ULL << Bits) - 1);
    if (Number == CIK_IMG_NUM_FORMAT_SRGB && Channel != 3)
        Value = Value <= 0.04045 ? Value / 12.92 : pow((Value + 0.055) / 1.055, 2.4);
    return Value;
}

static ULONG MsaaEncode(double Value, ULONG Bits, ULONG Number, ULONG Channel)
{
    const ULONG Mask = Bits == 32 ? MAXULONG : (1UL << Bits) - 1;

    if (Number == CIK_IMG_NUM_FORMAT_UINT || Number == CIK_IMG_NUM_FORMAT_SINT)
        return (ULONG)(LONGLONG)Value & Mask;
    Value = min(1.0, max(Number == CIK_IMG_NUM_FORMAT_SNORM ? -1.0 : 0.0, Value));
    if (Number == CIK_IMG_NUM_FORMAT_SNORM)
        return (ULONG)(LONG)nearbyint(Value * (Mask >> 1)) & Mask;
    if (Number == CIK_IMG_NUM_FORMAT_SRGB && Channel != 3)
        Value = Value <= 0.0031308 ? Value * 12.92 : 1.055 * pow(Value, 1 / 2.4) - 0.055;
    return (ULONG)nearbyint(Value * Mask) & Mask;
}

/* Channel count and width of a color or image data format; both use the same codes. */
static ULONG MsaaChannels(ULONG Data, ULONG *Bits)
{
    static const UCHAR Shapes[17][2] = {{0, 0}, {1, 8}, {1, 16}, {2, 8}, {1, 32}, {2, 16}, {0, 0}, {0, 0}, {0, 0},
                                        {4, 10}, {4, 8}, {2, 32}, {4, 16}, {0, 0}, {4, 32}, {0, 0}, {3, 5}};
    CHECK(Data < RTL_NUMBER_OF(Shapes) && Shapes[Data][0]);
    *Bits = Shapes[Data][1];
    return Shapes[Data][0];
}

/* Bits 10 is 10_10_10_2 and bits 5 is 5_6_5. */
static ULONG MsaaBytes(ULONG Channels, ULONG Bits)
{
    return Bits == 10 ? 4 : Bits == 5 ? 2 : Channels * Bits / 8;
}

static VOID MsaaTexel(PUCHAR Texel, ULONG Data, ULONG Number, double *Values, BOOLEAN Write)
{
    ULONG Bits, Channels = MsaaChannels(Data, &Bits), i, Shift = 0;

    for (i = 0; i < Channels; ++i)
    {
        const BOOLEAN Packed = Bits == 10 || Bits == 5;
        const ULONG Width = Bits == 10 && i == 3 ? 2 : Bits == 5 && i == 1 ? 6 : Bits;
        ULONGLONG Word = 0;
        const PUCHAR At = Texel + (Packed ? 0 : i * Bits / 8);
        const ULONG Bytes = MsaaBytes(1, Bits), Mask = Width == 32 ? MAXULONG : (1UL << Width) - 1;

        memcpy(&Word, At, Bytes);
        if (Write)
        {
            Word = (Word & ~((ULONGLONG)Mask << Shift)) | (ULONGLONG)MsaaEncode(Values[i], Width, Number, i) << Shift;
            memcpy(At, &Word, Bytes);
        }
        else
            Values[i] = MsaaDecode((ULONG)(Word >> Shift) & Mask, Width, Number, i);
        Shift += Packed ? Width : 0;
    }
    for (; !Write && i < 4; ++i)
        Values[i] = 0;
}

static VOID MsaaDraw(VOID)
{
    const ULONG Info = Registers[mmCB_COLOR0_INFO], Data = (Info >> 2) & 31, Swap = (Info >> 11) & 3;
    const ULONG Number = ((Info >> 8) & 7) == CIK_NUMBER_SRGB ? CIK_IMG_NUM_FORMAT_SRGB : (Info >> 8) & 7;
    const ULONG Attrib = Registers[mmCB_COLOR0_INFO + 1], Samples = 1 << ((Attrib >> 12) & 7);
    const ULONG Pitch = ((Registers[mmCB_COLOR0_BASE + 1] & 0x7FF) + 1) * 8;
    const ULONG Export = Registers[mmSPI_SHADER_COL_FORMAT];
    const ULONGLONG Ps = Registers[mmSPI_SHADER_PGM_LO_PS] * 256ULL - Gfx3d.ShaderBo.GpuMcAddr;
    const ULONG *User = &Registers[mmSPI_SHADER_USER_DATA_PS_0], Users = (Registers[mmSPI_SHADER_USER_DATA_PS_0 - 1] >> 1) & 31;
    const BOOLEAN Integer = Number == CIK_IMG_NUM_FORMAT_UINT || Number == CIK_IMG_NUM_FORMAT_SINT;
    ULONG Bits, Channels = MsaaChannels(Data, &Bits), i, x, y, s, Bpp;
    double Shader[4], Stored[4];
    PUCHAR Base;

    CHECK((Attrib & 31) == 14 && ((Attrib >> 5) & 31) == 14 && (Samples == 4 || Samples == 8));
    CHECK((Info & CIK_CB_INFO_FMASK_COMP_DISABLE) && !(Info & CIK_CB_INFO_LINEAR_GENERAL));
    CHECK(!!(Info & CIK_CB_INFO_BLEND_BYPASS) == Integer && !!(Info & CIK_CB_INFO_BLEND_CLAMP) == !Integer);
    CHECK(Export == (!Integer || Bits == 32 ? 9u : Number == CIK_IMG_NUM_FORMAT_SINT ? 8u : 7u));
    if (Ps == PS4_GCN_PS_COLOR_OFFSET)
    {
        const ULONG *Vb = &Registers[0x2C4C]; /* SPI_SHADER_USER_DATA_VS_0 */
        const PS4GPU_VERTEX *Vertex = FromMc(Vb[0] | (ULONGLONG)(Vb[1] & 0xFFFF) << 32, sizeof(*Vertex));
        CHECK(!Integer);
        Shader[0] = Vertex->R; Shader[1] = Vertex->G; Shader[2] = Vertex->B; Shader[3] = Vertex->A;
    }
    else if (Ps == PS4_GCN_PS_OCCLUSION_PROBE_OFFSET)
        for (i = 0; i < 4; ++i)
            Shader[i] = Integer ? 0x3F800000 : 1.0;
    else if (Ps == PS4_GCN_PS_MSAA_INTEGER32_CLEAR_OFFSET)
    {
        CHECK(Users == 4 && Bits == 32);
        for (i = 0; i < 4; ++i)
            Shader[i] = Number == CIK_IMG_NUM_FORMAT_SINT ? (double)(LONG)User[i] : User[i];
    }
    else
    {
        static const ULONG Drawn[2] = {0x00130071, 0x0035002B};
        CHECK(Ps == PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET || Ps == PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET);
        CHECK(Bits < 32 && (Ps != PS4_GCN_PS_MSAA_INTEGER_CLEAR_OFFSET || Users == 2));
        for (i = 0; i < 4; ++i)
        {
            const ULONG Half = ((Ps == PS4_GCN_PS_MSAA_INTEGER_DRAW_OFFSET ? Drawn : User)[i / 2] >> (16 * (i & 1))) & 0xFFFF;
            Shader[i] = Number == CIK_IMG_NUM_FORMAT_SINT ? (double)(int16_t)Half : Half;
        }
    }
    if (MsaaIntegerRounds && Integer)
        Shader[1] += 1;
    if (MsaaSwapsRedBlue)
    {
        const double Red = Shader[0];
        Shader[0] = Shader[2];
        Shader[2] = Red;
    }
    for (i = 0; i < Channels; ++i)
        Stored[i] = Shader[Swap == CIK_SWAP_STD_REV ? 2 - i : Swap == CIK_SWAP_ALT ? (i == 3 ? 3 : 2 - i) : Swap == CIK_SWAP_ALT_REV ? (i + 3) % 4 : i];
    Bpp = MsaaBytes(Channels, Bits);
    CHECK(Swap == CIK_SWAP_STD || (Swap == CIK_SWAP_ALT && Channels == 4) || (Swap == CIK_SWAP_ALT_REV && Channels == 1) ||
          (Swap == CIK_SWAP_STD_REV && Bits == 5));
    Base = FromMc(Registers[mmCB_COLOR0_BASE] * 256ULL, (ULONGLONG)Pitch * 9 * Bpp * Samples);
    for (y = 0; y < 9; ++y)
        for (x = 0; x < 17; ++x)
            for (s = 0; s < Samples; ++s)
                if (Registers[mmPA_SC_AA_MASK_X0Y0_X1Y0] >> s & 1)
                    MsaaTexel(Base + ((y * Pitch + x) * Samples + s) * Bpp, Data, Number, Stored, TRUE);
}

static VOID MsaaDispatch(VOID)
{
    const ULONG *Table = FromMc(Shadow[mmCOMPUTE_USER_DATA_0] | (ULONGLONG)Shadow[mmCOMPUTE_USER_DATA_0 + 1] << 32,
                                PS4_3D_CS_TBL_UAV_DIM_OFFSET + 16);
    const ULONG *Src = Table + PS4_3D_CS_TBL_SRV_OFFSET / 4, *Dst = Table + PS4_3D_CS_TBL_UAV_OFFSET / 4;
    const ULONGLONG Cs = Shadow[mmCOMPUTE_PGM_LO] * 256ULL - Gfx3d.ShaderBo.GpuMcAddr;
    const ULONG Samples = 1 << ((Src[3] >> 16) & 15), Data = (Src[1] >> 20) & 63, Number = (Src[1] >> 26) & 15;
    const ULONG DstData = (Dst[1] >> 20) & 63, DstNumber = (Dst[1] >> 26) & 15;
    const BOOLEAN One = Cs == PS4_GCN_CS_MSAA_SAMPLE_OFFSET;
    ULONG Bits, Channels = MsaaChannels(Data, &Bits), Bpp = MsaaBytes(Channels, Bits), x, y, s, c;
    ULONG DstBits, DstChannels = MsaaChannels(DstData, &DstBits), DstBpp = MsaaBytes(DstChannels, DstBits);
    PUCHAR From, To;

    CHECK(One ? Shadow[mmCOMPUTE_USER_DATA_0 + 2] < Samples :
          Cs == (Number == CIK_IMG_NUM_FORMAT_SRGB ? PS4_GCN_CS_SRGB_RESOLVE_OFFSET :
                 Samples == 4 ? PS4_GCN_CS_RESOLVE4_OFFSET : PS4_GCN_CS_RESOLVE8_OFFSET));
    CHECK(DstNumber != CIK_IMG_NUM_FORMAT_SRGB && (Dst[3] & 7) == CIK_SQ_SEL_X);
    From = FromMc((Src[0] | (ULONGLONG)(Src[1] & 0xFF) << 32) << 8, 1);
    To = FromMc((Dst[0] | (ULONGLONG)(Dst[1] & 0xFF) << 32) << 8, 1);
    for (y = 0; y < 9; ++y)
        for (x = 0; x < 17; ++x)
        {
            double Sum[4] = {0}, Values[4], Swizzled[4];
            for (s = 0; s < Samples; ++s)
            {
                if (One && s != Shadow[mmCOMPUTE_USER_DATA_0 + 2])
                    continue;
                MsaaTexel(From + ((y * (((Src[4] >> 13) & 0x3FFF) + 1) + x) * Samples + s) * Bpp, Data, Number, Values, FALSE);
                for (c = 0; c < 4; ++c)
                {
                    const ULONG Select = (Src[3] >> (3 * c)) & 7;
                    Swizzled[c] = Select >= 4 ? Values[Select - 4] : Select;
                    Sum[c] += Swizzled[c] / (One ? 1 : Samples);
                }
            }
            if (Number == CIK_IMG_NUM_FORMAT_SRGB)
                for (c = 0; c < 3; ++c)
                    Sum[c] = MsaaEncode(Sum[c], 8, CIK_IMG_NUM_FORMAT_SRGB, c) / 255.0;
            MsaaTexel(To + y * ((((Dst[4] >> 13) & 0x3FFF) + 1) * DstBpp) + x * DstBpp, DstData, DstNumber, Sum, TRUE);
        }
}

static VOID ShadeMsaaFormats(ULONG Submit)
{
    if (LastDraw.Count)
        MsaaDraw();
    else if (Dispatches)
        MsaaDispatch();
    else
        CHECK(CopiedBytes);
}

static VOID TestMsaaFormats(VOID)
{
    /* Clear, draw, copy, one load per sample, and a resolve for the eight that are not integers. */
    const ULONG Expected = 25 * (3 + 4) + 8 + 23 * (3 + 8) + 8;
    ULONG i, Extended = 0;

    for (i = 0; i < 128; ++i)
        Extended += Ps4WddmIsMsaaExtendedFormat(i);
    CHECK(Extended == RTL_NUMBER_OF(Ps4MsaaFormatProbeCases));
    for (i = 0; i < RTL_NUMBER_OF(Ps4MsaaFormatProbeCases); ++i)
        CHECK(Ps4WddmIsMsaaExtendedFormat(Ps4MsaaFormatProbeCases[i].Format));

    CHECK(Ps4Gfx3dProbeMsaaFormats(&Gfx3d, FALSE) == STATUS_NOT_SUPPORTED && !Submits);
    Gfx.Config.MacroTileModeArray[0] = PS4_GFX7_MSAA_FMASK4_MACRO;
    Gfx.Config.MacroTileModeArray[2] = PS4_GFX7_MSAA_FMASK8_MACRO;
    Gfx.Config.MacroTileModeArray[3] = PS4_GFX7_MSAA_COLOR_MACRO;
    Gfx.Config.MacroTileModeArray[4] = PS4_GFX7_MSAA_COLOR64_MACRO;
    Gfx.Config.MacroTileModeArray[5] = PS4_GFX7_MSAA_COLOR128_MACRO;
    Gfx.Config.TileModeArray[14] = 4UL << 2;
    Shade = ShadeMsaaFormats;
    CHECK(Ps4Gfx3dProbeMsaaFormats(&Gfx3d, FALSE) == STATUS_SUCCESS);
    CHECK(Submits == Expected && Gfx3d.ResolveProbeBo.Size == 0);
    Report("MSAA formats probe");

    /* A wrong clear or draw must not open the formats, and the probe still visits all of them. */
    MsaaIntegerRounds = TRUE;
    CHECK(Ps4Gfx3dProbeMsaaFormats(&Gfx3d, FALSE) == STATUS_DATA_ERROR && Submits == Expected);
    MsaaIntegerRounds = FALSE;

    Submits = MaxDwords = 0;
    CHECK(Ps4Gfx3dProbeMsaaFormats(&Gfx3d, TRUE) == STATUS_SUCCESS);
    CHECK(Submits == 2 * (3 + 4 + 1) + 2 * (3 + 8 + 1) && Gfx3d.ResolveProbeBo.Size == 0);
    Report("MSAA opaque formats probe");
    MsaaSwapsRedBlue = TRUE;
    CHECK(Ps4Gfx3dProbeMsaaFormats(&Gfx3d, TRUE) == STATUS_DATA_ERROR);
    MsaaSwapsRedBlue = FALSE;
    Shade = NULL;
    Submits = MaxDwords = 0;
}

/* The fixture does not raster, so the probes report wrong data. They must still build and
 * submit every command: a rejected one closes the gates of all MSAA formats. */
static VOID TestMsaaProbeCommands(VOID)
{
    ULONG Combined;

    Gfx.Config.TileModeArray[1] = 0x800B10;
    Gfx.Config.TileModeArray[2] = 0x801310;
    Gfx.Config.MacroTileModeArray[1] = 0xD4;
    CHECK(Ps4Gfx3dProbeMsaaRaster(&Gfx3d, FALSE, FALSE, FALSE) == STATUS_DATA_ERROR);
    Combined = Submits + 3 * (4 + 2) + 3 * (8 + 2);
    Report("MSAA raster probe");
    CHECK(Ps4Gfx3dProbeMsaaRaster(&Gfx3d, FALSE, TRUE, FALSE) == STATUS_DATA_ERROR && Submits == Combined);
    Report("MSAA raster probe with depth");
    CHECK(Ps4Gfx3dProbeMsaaRaster(&Gfx3d, FALSE, FALSE, TRUE) == STATUS_DATA_ERROR);
    Report("MSAA sRGB raster probe");
    CHECK(Ps4Gfx3dProbeMsaaDepth(&Gfx3d, FALSE) == STATUS_DATA_ERROR);
    Report("MSAA depth probe");
    CHECK(Ps4Gfx3dProbeMsaaDepth(&Gfx3d, TRUE) == STATUS_DATA_ERROR);
    Report("MSAA Z24 probe");
    CHECK(Ps4Gfx3dProbeMsaaDepthSrv(&Gfx3d, PS4_3D_FMT_D16_UNORM) == STATUS_DATA_ERROR);
    CHECK(Ps4Gfx3dProbeMsaaDepthSrv(&Gfx3d, PS4_3D_FMT_D32_FLOAT) == STATUS_DATA_ERROR);
    CHECK(Ps4Gfx3dProbeMsaaDepthSrv(&Gfx3d, PS4_3D_FMT_D32_FLOAT_S8X24_UINT) == STATUS_DATA_ERROR);
    Report("MSAA depth SRV probes");
}

static VOID TestScratchDispatch(VOID)
{
    static struct { PS4_WDDM_3D_CMD Cmd; UCHAR Ext[256]; } Record;
    static PS4_WDDM_3D_ADDRS Addrs;
    PS4_WDDM_3D_CMD *Cmd = &Record.Cmd;
    PS4_3D_SRV_BINDING *Ring;
    PS4_GPU_ALLOC Slot, Target;
    ULONG i;

    CHECK(Allocate(PS4_WDDM_GFX_IB_SLOT_SIZE, 4096, &Slot) == STATUS_SUCCESS);
    CHECK(Allocate(4096, 4096, &Target) == STATUS_SUCCESS);
    Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
    Cmd->Size = sizeof(*Cmd);
    Cmd->Op = PS4_3D_OP_DISPATCH;
    Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
    Cmd->Cs.CodeSizeBytes = 4;
    Cmd->Cs.CodeAddress = Addrs.CsCode = Target.GpuMcAddr;
    Cmd->Cs.PgmRsrc2 = 0x20;
    for (i = 0; i < 3; ++i)
        Cmd->DispatchGroups[i] = 1;
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS && Shadow[0x2E18] == 0);
    Ring = AppendSection(Cmd, PS4_3D_EXT_STAGE_SCRATCH, 0);
    Ring->Address = Addrs.Scratch = ScratchMc;
    Ring->Flags = PS4_3D_SRV_FLAG_BUFFER;
    Ring->Width = 1024 * 1024;
    Ring->ByteSize = 20 * 1024 * 1024 + 4096;
    Cmd->Cs.PgmRsrc2 |= PS4_3D_RSRC2_SCRATCH_EN;
    CHECK(Ps4WddmRecordSize(Cmd, sizeof(Record)) == Cmd->Size && Ps4WddmValidExtLayout(Cmd));
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_NOT_SUPPORTED);
    Gfx3d.ShaderScratchEnabled = TRUE;
    Shadow[0xA1BA] = 0x1234;
    CHECK(BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CHECK(Shadow[0x2E18] == (20 | 1024 << 12) && Shadow[0xA1BA] == 0x1234);
    CHECK((Shadow[0x2E13] & 1) != 0); /* COMPUTE_PGM_RSRC2 */
    CHECK(!memcmp((PUCHAR)Slot.CpuVa + PS4_WDDM_3D_SLOT_CS_TBL_OFF + PS4_3D_CS_TBL_SCRATCH, ScratchDesc, 16));
    /* The widest wave that the register can name. */
    Ring->Width = PS4_3D_SCRATCH_MAX_WAVE;
    Ring->ByteSize = 16 * PS4_3D_SCRATCH_MAX_WAVE;
    CHECK(Ps4WddmValidExtLayout(Cmd) && BuildDraw(Cmd, &Addrs, &Slot) == STATUS_SUCCESS);
    CHECK(Shadow[0x2E18] == (16 | 0x1FFF << 12));
    Gfx3d.ShaderScratchEnabled = FALSE;
    Report("dispatch with a scratch ring");
}

/* A slot that repeats the one before keeps its descriptor; every other one gets its own. */
static void TestSamplerSlots(void)
{
    PS4_3D_SAMPLER_DESC samplers[8] = {0};
    ULONG table[8 * 4], kept_table[8 * 4], desc[4], kept[4], pass, i;

    samplers[1].MaxLod = samplers[2].MaxLod = samplers[3].MaxLod = 4.0f;
    samplers[3].ComparisonFunc = PS4_3D_CMP_LESS;
    samplers[3].Flags = PS4_3D_SAMP_COMPARISON;
    samplers[4].BorderColor[3] = samplers[5].BorderColor[3] = 0.25f;
    samplers[4].AddressW = samplers[5].AddressW = PS4_3D_ADDR_BORDER;
    samplers[6].MipLodBias = samplers[7].MipLodBias = -1.0f;
    for (pass = 0; pass < 2; ++pass)
    {
        memset(table, 0, sizeof(table));
        memset(kept_table, 0, sizeof(kept_table));
        for (i = 0; i < 8; ++i)
        {
            Ps4WddmBuildBorderSamplerDesc(&samplers[i], i, pass ? table : NULL, desc);
            Ps4WddmBuildNextSamplerDesc(samplers, i, i, pass ? kept_table : NULL, kept);
            CHECK(!memcmp(desc, kept, sizeof(desc)));
        }
        CHECK(!memcmp(table, kept_table, sizeof(table)));
    }
}

/* A buffer copy on the GFX ring needs the switch, and flushes on both sides. */
static void TestBufferCopy(void)
{
    static ULONG memory[PS4_WDDM_GFX_IB_SLOT_SIZE / 4];
    const ULONG flush = PM4_TC_WB_ACTION_ENA | PM4_TC_ACTION_ENA | PM4_TCL1_ACTION_ENA;
    const ULONG expected[] = {
        PM4_PACKET3(PM4_SURFACE_SYNC, 3), flush, 0xffffffff, 0, 10,
        PM4_PACKET3(0x50, 5), 0xe0300000, 0x23450000, 1, 0x23460000, 1, 0x400,
        PM4_PACKET3(PM4_SURFACE_SYNC, 3), flush, 0xffffffff, 0, 10,
        PM4_PACKET3(PM4_PFP_SYNC_ME, 0), 0};
    PS4_WDDM_3D_CMD cmd = {.Magic = PS4_WDDM_3D_CMD_MAGIC, .Version = PS4_WDDM_3D_CMD_VERSION,
                           .Size = sizeof(cmd), .Op = PS4_3D_OP_COPY_LINEAR, .CopyWidth = 0x400};
    PS4_WDDM_3D_ADDRS addrs = {.Src = 0x123450000ULL, .Dst = 0x123460000ULL};
    ULONGLONG mc;
    ULONG dwords;

    CHECK(Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, &cmd, &addrs, FALSE, memory, 0x100000, sizeof(memory),
                                 &mc, &dwords) == STATUS_NOT_SUPPORTED);
    Gfx3d.GfxBufferCopies = TRUE;
    CHECK(Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, &cmd, &addrs, FALSE, memory, 0x100000, sizeof(memory),
                                 &mc, &dwords) == STATUS_SUCCESS);
    CHECK(dwords >= RTL_NUMBER_OF(expected) &&
          !memcmp((PUCHAR)memory + (mc - 0x100000), expected, sizeof(expected)));
    addrs.Dst = addrs.Src + 0x3fc;
    CHECK(Ps4Gfx3dBuildWddmCmdIb(&Gfx3d, &cmd, &addrs, FALSE, memory, 0x100000, sizeof(memory),
                                 &mc, &dwords) == STATUS_INVALID_ADDRESS);
    Gfx3d.GfxBufferCopies = FALSE;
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
    TestSamplerSlots();
    TestBufferCopy();
    TestDrawHazards();
    TestHtile();
    TestTessellationDraws();
    TestTessellationGeometryDraws();
    TestStreamOutputDrawState();
    TestTessellationLayouts();
    TestTessellationResources();
    TestTessellationVolumes();
    TestTessellationInstances();
    TestScratchDispatch();
    TestMsaaFormats();
    TestMsaaProbeCommands();
    return 0;
}
