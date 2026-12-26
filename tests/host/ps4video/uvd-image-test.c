/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Validate Liverpool UVD 5.0 bring-up without hardware
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include "h264-au.h"
#include "ps4_uvd_test_idr.h"
#include "ps4_fw.h"
#include "ps4_log.h"
#include "dxva-host.h"
#include <ps4/ps4uvd_dxva.h>

#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static UCHAR Firmware[314168];
_Alignas(ULONG) static UCHAR Vcpu[0x2B3001];
_Alignas(PAGE_SIZE) static ULONG BootRing[1025];
static ULONGLONG BootGartPtes[PS4_GMC7_GART_PAGE_COUNT];
static const ULONGLONG BootRingPhys = UINT64_C(0x12345000);
static PS4_GMC7_STATE BootGmc;
static ULONGLONG RingMcAddress;
static BOOLEAN FailFirmwareLoad, FailRingAlloc, FailGttFree;
static BOOLEAN FirmwareOpen, VcpuAllocated, RingAllocated, DmaBarrier, HdpFlushed;
static ULONG VcpuAllocs, RingAllocs;
static enum { ReadbackOk, BadPayload, BadVcpuTail, BadRing } ReadbackFault;
static BOOLEAN CorruptEcho;
static ULONG AliasEchoBarriers;
static BOOLEAN DmaAdmissionActive;
static ULONG DmaAdmissionAcquires, DmaAdmissionReleases;
static BOOLEAN PreparingAliasEcho;
static ULONG SrbmMmio[0x399];
static unsigned int RegisterReads;
static int Irql;

static ULONG UvdMmio[0x3DBE];
static BOOLEAN RegisterProbeActive;
static size_t RegisterProbeReads;
static const ULONG RegisterProbeOrder[] =
{
    0x394, 0x398, 0x3DAF, 0x3D98, 0x3DA0, 0x3D2A, 0x3D2B, 0x3BE4, 0x3BE5, 0x3D3D, 0x3D67,
    0x861, 0x878, 0x3DA9, 0x3DA1, 0x3DA3, 0x3C69, 0x3C68, 0x3DA4, 0x3DA5, 0x263E, 0x3BD3, 0x3BD4, 0x3BD5
};
static BOOLEAN StopTestActive;
static BOOLEAN SrbmPulseActive, SrbmPulseDropAssert, SrbmPulseBlocked, SrbmPulseDropsBatch;
static BOOLEAN SrbmTrafficActive;
static ULONG SrbmTrafficAfterReset;
static ULONG SrbmTrafficAfterRestore;
static ULONG *SrbmTrafficRacingFence;
static UCHAR *SrbmTrafficLateWrite;
static ULONG SrbmTrafficWindows;
static ULONG SrbmPulseWrites;
static ULONG StopReads, StopWrites, StallUs;
static volatile ULONG *IgnoredStopRegister;
static ULONG BeforeReset, AfterReset;
static ULONG PreDrainReads, PostDrainReads;
static ULONG PreHubStatus, PostHubStatus, PreHubReads, PostHubReads;
static ULONG SrbmStopReads;
typedef enum
{
    EchoOff, EchoComplete, EchoRptrOnly, EchoContextOnly, EchoIgnoreWrite, EchoLostMmio, EchoWrongFence,
    EchoNoFeedback, EchoWrongFeedback, EchoFailedFeedback, EchoBlocked
} ECHO_MODE;
static ECHO_MODE EchoMode;
static PS4_UVD_BOOT_BUFFERS *EchoOwner;
static ULONG EchoReads, EchoWrites, EchoToken;
static ULONG McTrafficReads;
static BOOLEAN AliasEchoActive;
static ULONGLONG AliasEchoAddress;
static ULONG AliasEchoVmId;
_Alignas(PAGE_SIZE) static union
{
    PS4_UVD_H264_UPLOAD_HEADER Header;
    UCHAR Bytes[3 * PAGE_SIZE];
} DecodeUpload;
static ULONG DecodeDpb[2359296 / sizeof(ULONG)];
static ULONG DecodeTarget[147456 / sizeof(ULONG)];
static ULONG WorkspaceAllocs, FailWorkspaceAllocation, InvalidWorkspaceMapping;
static PS4_UVD_H264_UPLOAD_HEADER *DecodeHeader;
static ULONG DecodeDelays;
static BOOLEAN Nv12ReadbackActive;
static ULONG Nv12ReadbackFlushes;
static ULONGLONG InterruptTime;
static PS4_UVD_BOOT_BUFFERS *StartingOwner;
static ULONG StartWrites, StartDelays, StartDropRegister;
static BOOLEAN StartReportReady;
static LONG DxvaTransportStatus;
static ULONG DxvaTransportCalls;
static const UCHAR Sps[] = {
    0x67, 0x4D, 0x40, 0x0D, 0xEC, 0xA0, 0xA0, 0xCF, 0xCF, 0x08, 0x00, 0x00, 0x03,
    0x00, 0x08, 0x00, 0x00, 0x03, 0x01, 0xE0, 0x78, 0xA1, 0x4C, 0xB0
};

void
Ps4GpuLog(PS4_GPU_LOG_LEVEL Level, PCSTR Format, ...)
{
    (void)Level;
    fputs(Format, stderr);
}

LONG
Ps4KmtUvdDecodePicture(const PS4KMT_UVD_DECODER *Decoder, const PS4_UVD_H264_PICTURE *Picture,
                      const void *Vcl, ULONG VclBytes, void *Nv12, ULONG Nv12Bytes)
{
    ++DxvaTransportCalls;
    CHECK(Decoder->VisibleWidth == 4 && Decoder->VisibleHeight == 4);
    CHECK(Picture->CodedWidth == 320 && Picture->CodedHeight == 192);
    CHECK(Vcl != NULL && VclBytes == Picture->BitstreamBytes && Nv12Bytes == 24);
    for (ULONG Index = 0; Index < Nv12Bytes; ++Index)
        ((UCHAR *)Nv12)[Index] = (UCHAR)Index;
    return DxvaTransportStatus;
}

int
KeGetCurrentIrql(void)
{
    return Irql;
}

NTSTATUS
Ps4FwLoadExpected(PCWSTR Name, USHORT IpMajor, USHORT IpMinor, ULONG UcodeVersion,
                  PPS4_FW_IMAGE Image)
{
    CHECK(!FirmwareOpen && wcscmp(Name, L"liverpool_refresh_uvd.bin") == 0);
    CHECK(IpMajor == 5 && IpMinor == 0);
    CHECK(UcodeVersion == PS4_UVD_LIVERPOOL_UCODE_VER);
    if (FailFirmwareLoad)
        return STATUS_OBJECT_NAME_NOT_FOUND;

    *Image = (PS4_FW_IMAGE){.RawBuffer = Firmware, .RawSize = sizeof(Firmware)};
    FirmwareOpen = TRUE;
    return STATUS_SUCCESS;
}

void
Ps4FwFree(PPS4_FW_IMAGE Image)
{
    CHECK(FirmwareOpen && Image->RawBuffer == Firmware);
    FirmwareOpen = FALSE;
    memset(Image, 0, sizeof(*Image));
}

BOOLEAN
Ps4Gmc7AcquireDmaAdmission(PPS4_GMC7_STATE Gmc)
{
    CHECK(Gmc == &BootGmc && !DmaAdmissionActive);
    DmaAdmissionActive = TRUE;
    ++DmaAdmissionAcquires;
    return TRUE;
}

VOID
Ps4Gmc7ReleaseDmaAdmission(PPS4_GMC7_STATE Gmc)
{
    CHECK(Gmc == &BootGmc && DmaAdmissionActive);
    DmaAdmissionActive = FALSE;
    ++DmaAdmissionReleases;
}

NTSTATUS
Ps4Gmc7VramAlloc(PPS4_GMC7_STATE Gmc, ULONGLONG Size, ULONGLONG Alignment,
                BOOLEAN MapCpuVa, PPS4_GPU_ALLOC Alloc)
{
    if (!FirmwareOpen)
    {
        PVOID Mapping;
        ULONG Offset;
        CHECK(Gmc == &BootGmc && VcpuAllocated && RingAllocated && Alignment == PAGE_SIZE && MapCpuVa);
        if (FailWorkspaceAllocation == WorkspaceAllocs + 1)
            return STATUS_INSUFFICIENT_RESOURCES;
        switch (WorkspaceAllocs++)
        {
            case 0:
                CHECK(Size == 2357760);
                Mapping = DecodeDpb;
                Offset = 0x2000000;
                break;
            case 1:
                CHECK(Size == sizeof(DecodeTarget));
                Mapping = DecodeTarget;
                Offset = InvalidWorkspaceMapping == 2 ? 0x2000000 : 0x3000000;
                break;
            default:
                CHECK(WorkspaceAllocs == 3 && Size == 2 * PAGE_SIZE + 128);
                Mapping = &DecodeUpload;
                Offset = 0x1000000;
                break;
        }
        Size = (Size + PAGE_SIZE - 1) & ~((ULONGLONG)PAGE_SIZE - 1);
        *Alloc = (PS4_GPU_ALLOC){
            .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .Size = Size, .GpuMcAddr = Gmc->McFbBase + Offset,
            .CpuPhys = Gmc->VramPhysBase + Offset, .CpuVa = Mapping, .CpuVaMapped = TRUE,
            .PageCount = (ULONG)(Size / PAGE_SIZE)
        };
        if (InvalidWorkspaceMapping == WorkspaceAllocs && WorkspaceAllocs != 2)
            Alloc->CpuVaMapped = FALSE;
        return STATUS_SUCCESS;
    }
    CHECK(Gmc == &BootGmc && FirmwareOpen && Alignment == PAGE_SIZE && MapCpuVa && !RingAllocated);
    if (Size == PAGE_SIZE)
    {
        const ULONG RingOffset = 0x2B3000;
        CHECK(VcpuAllocated);
        *Alloc = (PS4_GPU_ALLOC){
            .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .Size = Size, .GpuMcAddr = Gmc->McFbBase + RingOffset,
            .CpuPhys = Gmc->VramPhysBase + RingOffset, .CpuVa = BootRing, .CpuVaMapped = TRUE, .PageCount = 1
        };
        RingAllocated = TRUE;
        ++RingAllocs;
        return STATUS_SUCCESS;
    }
    CHECK(!VcpuAllocated && Size == 0x2B3000);
    *Alloc = (PS4_GPU_ALLOC){
        .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .Size = Size, .GpuMcAddr = Gmc->McFbBase,
        .CpuPhys = Gmc->VramPhysBase, .CpuVa = Vcpu, .CpuVaMapped = TRUE, .PageCount = (ULONG)(Size / PAGE_SIZE)
    };
    VcpuAllocated = TRUE;
    ++VcpuAllocs;
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4Gmc7GttAlloc(PPS4_GMC7_STATE Gmc, ULONGLONG Size, BOOLEAN ZeroInit, PPS4_GPU_ALLOC Alloc)
{
    CHECK(Gmc == &BootGmc && FirmwareOpen && VcpuAllocated && !RingAllocated &&
          Size == 4096 && !ZeroInit);
    if (FailRingAlloc)
        return STATUS_INSUFFICIENT_RESOURCES;

    *Alloc = (PS4_GPU_ALLOC){
        .Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .Size = Size, .GpuMcAddr = RingMcAddress,
        .CpuVa = BootRing, .CpuVaMapped = TRUE, .PageCount = 1,
        .GartStartPage = (ULONG)((RingMcAddress - Gmc->GartMcBase) / PAGE_SIZE)
    };
    if (Alloc->GartStartPage < RTL_NUMBER_OF(BootGartPtes))
        BootGartPtes[Alloc->GartStartPage] = BootRingPhys | 0x67;

    RingAllocated = TRUE;
    ++RingAllocs;
    return STATUS_SUCCESS;
}

void
Ps4Gmc7VramFree(PPS4_GMC7_STATE Gmc, PPS4_GPU_ALLOC Alloc)
{
    if (Alloc->CpuVa == &DecodeUpload || Alloc->CpuVa == DecodeTarget || Alloc->CpuVa == DecodeDpb)
    {
        CHECK(Gmc == &BootGmc && VcpuAllocated && RingAllocated && WorkspaceAllocs != 0);
        CHECK(Alloc->CpuVa == (WorkspaceAllocs == 3 ? (PVOID)&DecodeUpload :
                              WorkspaceAllocs == 2 ? (PVOID)DecodeTarget : (PVOID)DecodeDpb));
        --WorkspaceAllocs;
        memset(Alloc, 0, sizeof(*Alloc));
        return;
    }
    if (Alloc->CpuVa == BootRing)
    {
        CHECK(Gmc == &BootGmc && VcpuAllocated && RingAllocated && Alloc->Domain == PS4_GPU_ALLOC_DOMAIN_VRAM);
        RingAllocated = FALSE;
        memset(Alloc, 0, sizeof(*Alloc));
        return;
    }
    CHECK(Gmc == &BootGmc && VcpuAllocated && !RingAllocated && Alloc->CpuVa == Vcpu);
    VcpuAllocated = FALSE;
    memset(Alloc, 0, sizeof(*Alloc));
}

void
Ps4Gmc7GttFree(PPS4_GMC7_STATE Gmc, PPS4_GPU_ALLOC Alloc)
{
    CHECK(Gmc == &BootGmc && VcpuAllocated && RingAllocated && Alloc->CpuVa == BootRing);
    if (FailGttFree)
        return;
    if (Alloc->GartStartPage < RTL_NUMBER_OF(BootGartPtes))
        BootGartPtes[Alloc->GartStartPage] = 0;
    RingAllocated = FALSE;
    memset(Alloc, 0, sizeof(*Alloc));
}

PHYSICAL_ADDRESS
MmGetPhysicalAddress(PVOID Address)
{
    ULONG_PTR Offset = (ULONG_PTR)Address - (ULONG_PTR)&DecodeUpload;
    if (Offset < sizeof(DecodeUpload))
        return (PHYSICAL_ADDRESS){0x33400000 + (int64_t)Offset * 2};

    CHECK(RingAllocated && Address == BootRing);
    return (PHYSICAL_ADDRESS){(int64_t)BootRingPhys};
}

void
KeMemoryBarrier(void)
{
    if (PreparingAliasEcho)
    {
        ++AliasEchoBarriers;
        return;
    }
    CHECK(VcpuAllocated && RingAllocated);
    if (StartingOwner != NULL)
    {
        CHECK(StartingOwner->DmaState == Ps4UvdDmaDrainRequired);
        DmaBarrier = TRUE;
        return;
    }
    if (EchoMode != EchoOff)
    {
        CHECK(!EchoWrites || (DecodeHeader != NULL && DecodeHeader->Fence == EchoToken));
        DmaBarrier = TRUE;
        return;
    }
    if (!FirmwareOpen)
    {
        if (CorruptEcho && BootRing[960] == 0x3DBD)
            BootRing[0] ^= 1;
        return;
    }

    CHECK(BootRing[1022] == 0x3BFF && BootRing[1023] == 0 &&
          Vcpu[0] == Firmware[256] && Vcpu[0x2B2FFF] == 0);
    DmaBarrier = TRUE;
}

void
Ps4Gmc7FlushHdp(PPS4_GMC7_STATE Gmc)
{
    if (SrbmTrafficActive)
    {
        CHECK(Gmc == &BootGmc && SrbmPulseWrites != 0);
        return;
    }
    if (Nv12ReadbackActive && HdpFlushed)
    {
        CHECK(Gmc == &BootGmc && EchoWrites == 1 && DecodeHeader->Fence == EchoToken);
        ++Nv12ReadbackFlushes;
        return;
    }
    CHECK(Gmc == &BootGmc && DmaBarrier && !HdpFlushed);
    HdpFlushed = TRUE;
    if (EchoMode != EchoOff || StartingOwner != NULL)
        return;

    switch (ReadbackFault)
    {
        case ReadbackOk:
            break;
        case BadPayload:
            Vcpu[313911] ^= 1;
            break;
        case BadVcpuTail:
            Vcpu[0x2B2FFF] = 1;
            break;
        case BadRing:
            BootRing[1023] = 1;
            break;
    }
}

void
KeStallExecutionProcessor(ULONG Microseconds)
{
    if (SrbmTrafficActive)
    {
        StallUs += Microseconds;
        return;
    }
    CHECK(StopTestActive || EchoWrites == (AliasEchoActive ? 7 : 1));
    if (EchoMode != EchoOff && StallUs == 0)
    {
        if (EchoMode == EchoComplete || EchoMode == EchoRptrOnly)
            UvdMmio[0x3DA4] = UvdMmio[0x3DA5];
        if (EchoMode == EchoComplete || EchoMode == EchoContextOnly)
            UvdMmio[0x3DBD] = EchoToken;
        if (EchoMode == EchoLostMmio)
            UvdMmio[0x3DBD] = UINT32_MAX;
    }

    StallUs += Microseconds;
}

NTSTATUS
KeDelayExecutionThread(int Mode, BOOLEAN Alertable, LARGE_INTEGER *Interval)
{
    /* A 1 ms relative wait can cost a full scheduler tick. */
    InterruptTime += 156250;
    if (SrbmTrafficActive && SrbmPulseWrites == 2)
    {
        static const LONG Delays[] = {-10000, -100000, -1000000};
        CHECK(Mode == KernelMode && !Alertable && SrbmTrafficWindows < RTL_NUMBER_OF(Delays));
        CHECK(Interval->QuadPart == Delays[SrbmTrafficWindows++]);
        if (SrbmTrafficLateWrite && SrbmTrafficWindows == RTL_NUMBER_OF(Delays))
            *SrbmTrafficLateWrite ^= 1;
        return STATUS_SUCCESS;
    }
    if (SrbmPulseActive || SrbmTrafficActive)
    {
        CHECK(Mode == KernelMode && !Alertable && Interval->QuadPart == -50000);
        CHECK(SrbmPulseWrites == 1 && UvdMmio[0x398] == 0x40020);
        return STATUS_SUCCESS;
    }
    if (StartingOwner != NULL)
    {
        CHECK(Mode == KernelMode && !Alertable && StartingOwner->DmaState == Ps4UvdDmaDrainRequired);
        CHECK(Interval->QuadPart == (++StartDelays <= 3 ? -50000 : -10000));
        if (StartDelays == 4 && StartReportReady)
            UvdMmio[0x3DAF] |= 2;
        return STATUS_SUCCESS;
    }
    CHECK(Mode == KernelMode && !Alertable && Interval->QuadPart == -10000);
    CHECK(DecodeHeader != NULL && EchoOwner->DmaState == Ps4UvdDmaDrainRequired);
    if (++DecodeDelays == 1)
    {
        if (EchoMode == EchoNoFeedback || EchoMode == EchoWrongFeedback || EchoMode == EchoFailedFeedback)
        {
            UvdMmio[0x3DA4] = UvdMmio[0x3DA5];
            DecodeHeader->Fence = EchoToken;
        }
        if (DecodeHeader->Message[1] == 1 &&
            (EchoMode == EchoComplete || EchoMode == EchoWrongFeedback || EchoMode == EchoFailedFeedback))
        {
            DecodeHeader->Feedback[1] = DecodeHeader->Message[3] + (EchoMode == EchoWrongFeedback);
            DecodeHeader->Feedback[2] = EchoMode == EchoFailedFeedback;
            DecodeHeader->Feedback[3] = 1;
        }
        if (EchoMode == EchoComplete || EchoMode == EchoRptrOnly)
            UvdMmio[0x3DA4] = UvdMmio[0x3DA5];
        if (EchoMode == EchoComplete || EchoMode == EchoContextOnly)
            DecodeHeader->Fence = EchoToken;
        if (EchoMode == EchoLostMmio)
            UvdMmio[0x3DA4] = UINT32_MAX;
        if (EchoMode == EchoWrongFence)
        {
            UvdMmio[0x3DA4] = UvdMmio[0x3DA5];
            DecodeHeader->Fence = EchoToken + 1;
        }
    }
    return STATUS_SUCCESS;
}

ULONGLONG
KeQueryInterruptTime(void)
{
    return InterruptTime;
}

ULONG
READ_REGISTER_ULONG(volatile ULONG *Register)
{
    if (SrbmTrafficActive)
    {
        if (Register == &UvdMmio[0x847])
        {
            if (SrbmTrafficRacingFence)
                *SrbmTrafficRacingFence = 1;
            if (SrbmPulseWrites == 0)
                return 0x800;
            return SrbmPulseWrites == 1 ? SrbmTrafficAfterReset : SrbmTrafficAfterRestore;
        }
        CHECK(Register == &UvdMmio[0x398]);
        return *Register;
    }
    if (StartingOwner != NULL)
    {
        CHECK(Register >= UvdMmio && Register < UvdMmio + RTL_NUMBER_OF(UvdMmio));
        return *Register;
    }
    if (RegisterProbeActive)
    {
        CHECK(RegisterProbeReads < RTL_NUMBER_OF(RegisterProbeOrder));
        CHECK(Register == &UvdMmio[RegisterProbeOrder[RegisterProbeReads++]]);
        return *Register;
    }

    if (EchoMode != EchoOff)
    {
        if (Register == &UvdMmio[0x847])
        {
            CHECK(EchoOwner->ProbeMcTraffic && EchoWrites == 1 && DecodeHeader && !DecodeHeader->Fence);
            ++McTrafficReads;
            return 0xc00;
        }
        CHECK(Register == &UvdMmio[0x3DAF] || Register == &UvdMmio[0x3DA0] ||
              Register == &UvdMmio[0x3D98] || Register == &UvdMmio[0x3D3D] ||
              Register == &UvdMmio[0x3DA9] || Register == &UvdMmio[0x3DA3] || Register == &UvdMmio[0x3DA1] ||
              Register == &UvdMmio[0x3C69] || Register == &UvdMmio[0x3C68] ||
              Register == &UvdMmio[0x3DA4] || Register == &UvdMmio[0x3DA5] ||
              Register == &UvdMmio[0x3DBD]);
        ++EchoReads;
        return *Register;
    }

    if (StopTestActive)
    {
        ++StopReads;
        if (Register == &UvdMmio[0x394])
        {
            CHECK(StopWrites == 6);
            ++SrbmStopReads;
            return *Register;
        }
        if (Register == &UvdMmio[0x3D67])
        {
            if (StopWrites == 3)
                return ++PreDrainReads == 1 ? 0x40 : BeforeReset;
            CHECK(StopWrites == 4);
            return ++PostDrainReads == 1 ? 0x3E : AfterReset;
        }
        if (Register == &UvdMmio[0x847])
        {
            if (StopWrites == 3)
            {
                CHECK(PreDrainReads >= 2);
                ++PreHubReads;
                return PreHubStatus;
            }
            CHECK(StopWrites == 6 && SrbmStopReads != 0);
            ++PostHubReads;
            return PostHubStatus;
        }

        CHECK(Register == &UvdMmio[0x3D40] || Register == &UvdMmio[0x3DA9] ||
              Register == &UvdMmio[0x3D3D] || Register == &UvdMmio[0x3D98] ||
              Register == &UvdMmio[0x3DA0] || Register == &UvdMmio[0x3DAF]);
        return *Register;
    }

    CHECK(Register == &SrbmMmio[(RegisterReads % 2) ? 0x398 : 0x394]);
    ++RegisterReads;
    return *Register;
}

void
WRITE_REGISTER_ULONG(volatile ULONG *Register, ULONG Value)
{
    static const ULONG Order[] = {0x3D40, 0x3DA9, 0x3D3D, 0x3DA0, 0x3D98, 0x3DAF};

    CHECK(!RegisterProbeActive);
    if (SrbmTrafficActive)
    {
        CHECK(Register == &UvdMmio[0x398] && SrbmPulseWrites < 2);
        CHECK(Value == (SrbmPulseWrites++ == 0 ? 0x40020 : 0x20));
        *Register = Value;
        return;
    }
    if (StartingOwner != NULL)
    {
        CHECK(Register >= UvdMmio && Register < UvdMmio + RTL_NUMBER_OF(UvdMmio));
        CHECK(StartingOwner->DmaState == Ps4UvdDmaDrainRequired);
        ++StartWrites;
        if (Register == &UvdMmio[0x3DA0] && Value == 0)
        {
            CHECK(HdpFlushed && UvdMmio[0x3DA9] == 0x0101010C && (UvdMmio[0x3D3D] & 0x100) == 0);
            CHECK(UvdMmio[0x3C69] == (ULONG)StartingOwner->Ring.GpuMcAddr &&
                  UvdMmio[0x3C5F] == (ULONG)StartingOwner->Vcpu.GpuMcAddr);
        }
        if (Register == &UvdMmio[0x3DA9] && (Value & 0x10000) == 0)
            CHECK((UvdMmio[0x3DAF] & 2) != 0 && UvdMmio[0x3DA0] == 0);
        if (Register != &UvdMmio[StartDropRegister])
            *Register = Value;
        return;
    }
    if (EchoMode != EchoOff)
    {
        if (AliasEchoActive)
        {
            const ULONG Order[] = {0x3DA9, 0x3DBD, 0x3C69, 0x3C68, 0x3DA3, 0x3DA5, 0x3DA9};
            const ULONG Values[] = {0x0101010C, 0xCAFEDEAD, (ULONG)AliasEchoAddress,
                                    (ULONG)(AliasEchoAddress >> 32), AliasEchoVmId, 64, 0x0100010C};
            CHECK(EchoOwner->DmaState == Ps4UvdDmaDrainRequired);
            CHECK(EchoWrites < RTL_NUMBER_OF(Order) && Register == &UvdMmio[Order[EchoWrites]]);
            CHECK(Value == Values[EchoWrites++]);
            if (EchoMode != EchoIgnoreWrite || Register != &UvdMmio[0x3DA5])
                *Register = Value;
            return;
        }
        ULONG OldWritePointer = UvdMmio[0x3DA5];
        if (Register == &UvdMmio[0x3DA9])
        {
            CHECK(EchoWrites == 0 && Value == 0x0101010C && EchoOwner->DmaState == Ps4UvdDmaArmed);
            *Register = Value;
            return;
        }
        if (EchoMode == EchoBlocked)
            CHECK((UvdMmio[0x3DA9] & 0x10000) != 0);
        CHECK(EchoWrites++ == 0 && HdpFlushed && EchoOwner->DmaState == Ps4UvdDmaDrainRequired);
        CHECK(Register == &UvdMmio[0x3DA5] && Value == (OldWritePointer + 64) % 1024);
        if (DecodeHeader != NULL)
        {
            EchoToken = BootRing[OldWritePointer + 7];
            CHECK(BootRing[OldWritePointer] == 0x3C67 && BootRing[OldWritePointer + 12] == 0x3BC3 &&
                  BootRing[OldWritePointer + 13] == 0x80000000 && DecodeHeader->Fence == 0);
        }
        else
        {
            EchoToken = BootRing[OldWritePointer + 1];
            CHECK(BootRing[OldWritePointer] == 0x3DBD && EchoToken != UvdMmio[0x3DBD] && EchoToken != 0);
        }
        if (EchoMode != EchoIgnoreWrite)
            *Register = Value;
        return;
    }

    CHECK(StopTestActive && StopWrites < RTL_NUMBER_OF(Order));
    CHECK(Register == &UvdMmio[Order[StopWrites]]);
    if (StopWrites == 3)
        CHECK(PreDrainReads >= 2 && Value == 0x20FF);
    if (StopWrites == 4)
        CHECK(PostDrainReads >= 2);
    if (Register != IgnoredStopRegister)
        *Register = Value;
    ++StopWrites;
}

#define TEST_UVD_IO_BASE 0x6000
static ULONG StopPortIndex, IgnoredStopPortIndex;
static BOOLEAN StopPortLocked;

VOID
Ps4Gmc7AcquireIndirectAccess(PKIRQL OldIrql)
{
    CHECK(!StopPortLocked);
    *OldIrql = PASSIVE_LEVEL;
    StopPortLocked = TRUE;
}

VOID
Ps4Gmc7ReleaseIndirectAccess(KIRQL OldIrql)
{
    CHECK(StopPortLocked && OldIrql == PASSIVE_LEVEL);
    StopPortLocked = FALSE;
}

ULONG
READ_PORT_ULONG(PULONG Port)
{
    CHECK(StopTestActive && StopPortLocked);
    if ((ULONG_PTR)Port == TEST_UVD_IO_BASE)
        return StopPortIndex;
    CHECK((ULONG_PTR)Port == TEST_UVD_IO_BASE + 4 && StopPortIndex % 4 == 0 &&
          StopPortIndex / 4 < RTL_NUMBER_OF(UvdMmio));
    if (SrbmPulseActive)
    {
        CHECK(StopPortIndex == 4 * 0x398 || StopPortIndex == 4 * 0x394 || StopPortIndex == 4 * 0x847 ||
              (SrbmPulseBlocked && (StopPortIndex == 4 * 0x3DA9 || StopPortIndex == 4 * 0x3DA4 ||
                                    StopPortIndex == 4 * 0x3DA5 || StopPortIndex == 4 * 0x3DBD)));
        if (StopPortIndex == 4 * 0x847 && SrbmPulseWrites != 0)
            CHECK(SrbmPulseWrites == 1 && UvdMmio[0x398] == 0x40020);
        return UvdMmio[StopPortIndex / 4];
    }
    if ((StopPortIndex == 0xE50 && StopWrites == 0) || StopPortIndex == 0xE60)
        return UvdMmio[StopPortIndex / 4];
    return READ_REGISTER_ULONG(&UvdMmio[StopPortIndex / 4]);
}

void
WRITE_PORT_ULONG(PULONG Port, ULONG Value)
{
    CHECK(StopTestActive && StopPortLocked);
    if ((ULONG_PTR)Port == TEST_UVD_IO_BASE)
    {
        if (Value != IgnoredStopPortIndex)
            StopPortIndex = Value;
        return;
    }
    CHECK((ULONG_PTR)Port == TEST_UVD_IO_BASE + 4 && StopPortIndex % 4 == 0 &&
          StopPortIndex / 4 < RTL_NUMBER_OF(UvdMmio));
    if (SrbmPulseActive)
    {
        CHECK(StopPortIndex == 4 * 0x398 && SrbmPulseWrites < 2);
        CHECK(Value == (SrbmPulseWrites == 0 ? 0x40020 : 0x20));
        if (SrbmPulseWrites++ != 0 || !SrbmPulseDropAssert)
            UvdMmio[0x398] = Value;
        if (SrbmPulseBlocked && SrbmPulseDropsBatch && Value == 0x40020)
            UvdMmio[0x3DA5] = 0;
        return;
    }
    WRITE_REGISTER_ULONG(&UvdMmio[StopPortIndex / 4], Value);
}

ULONG
RtlComputeCrc32(ULONG InitialCrc, const UCHAR *Buffer, ULONG Length)
{
    ULONG Crc = ~InitialCrc;

    while (Length--)
    {
        Crc ^= *Buffer++;
        for (int Bit = 0; Bit < 8; ++Bit)
            Crc = (Crc >> 1) ^ ((Crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    return ~Crc;
}

static void
CheckBootSnapshot(void)
{
    PS4_UVD_BOOT_STATE State;
    const ULONG MmioBytes = sizeof(SrbmMmio);
    volatile UCHAR *Mmio = (volatile UCHAR *)SrbmMmio;

    SrbmMmio[0x394] = 0x80000;
    SrbmMmio[0x398] = 0x40000;
    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9924, 0x00710FC0, Mmio, MmioBytes, &State) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9923, 0x00710F20, Mmio, MmioBytes, &State) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes - 1, &State) ==
          STATUS_INVALID_PARAMETER);
    CHECK(RegisterReads == 0);

    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &State) ==
          STATUS_SUCCESS);
    CHECK(RegisterReads == 2);
    CHECK(State.SrbmStatus == 0x80000 && State.SrbmSoftReset == 0x40000);
    CHECK(State.Busy && !State.RequestPending && State.ResetAsserted);

    SrbmMmio[0x394] = 0x00020003;
    SrbmMmio[0x398] = 0x00000001;
    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &State) ==
          STATUS_SUCCESS);
    CHECK(!State.Busy && State.RequestPending && !State.ResetAsserted);

    SrbmMmio[0x398] = 0xFFFFFFFF;
    CHECK(Ps4UvdReadLiverpoolBootState(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &State) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(RegisterReads == 6);
    CHECK(State.SrbmStatus == 0x00020003 && State.SrbmSoftReset == 0x00000001);
}

static void
CheckRegisterSnapshot(void)
{
    const ULONG MmioBytes = (0x3DAF + 1) * sizeof(ULONG);
    volatile UCHAR *Mmio = (volatile UCHAR *)UvdMmio;
    PS4_UVD_REGISTER_SNAPSHOT Snapshot, Original;

    RegisterProbeActive = TRUE;
    memset(UvdMmio, 0, sizeof(UvdMmio));
    UvdMmio[0x394] = 0x20020040;
    UvdMmio[0x398] = 1;
    UvdMmio[0x3DAF] = 2;
    UvdMmio[0x3D98] = 0x200;
    UvdMmio[0x3D2A] = 0x8;
    UvdMmio[0x3D2B] = 0x04000030;
    UvdMmio[0x3BE4] = 0x2000;
    UvdMmio[0x3BE5] = 0x11;
    UvdMmio[0x3D3D] = 0x100;
    UvdMmio[0x3D67] = 0x240;
    UvdMmio[0x861] = 0x10001;
    UvdMmio[0x878] = 1;
    UvdMmio[0x3DA9] = 0x1100010C;
    UvdMmio[0x3DA1] = 5;
    UvdMmio[0x3DA3] = 3;
    UvdMmio[0x3C69] = 0x40877000;
    UvdMmio[0x3C68] = 0xF;
    UvdMmio[0x3DA4] = 64;
    UvdMmio[0x3DA5] = 128;
    UvdMmio[0x263E] = 0x12011003;
    UvdMmio[0x3BD3] = 0x12011001;
    UvdMmio[0x3BD4] = 0x12011002;
    UvdMmio[0x3BD5] = 0x12011004;

    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9924, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes - 1, &Snapshot) ==
          STATUS_INVALID_PARAMETER);
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio + 1, MmioBytes, &Snapshot) ==
          STATUS_INVALID_PARAMETER);
    CHECK(RegisterProbeReads == 0);

    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_SUCCESS);
    CHECK(RegisterProbeReads == RTL_NUMBER_OF(RegisterProbeOrder));
    CHECK(Snapshot.SrbmStatus == 0x20020040 && Snapshot.SrbmSoftReset == 1 &&
          Snapshot.Status == 2 && Snapshot.VcpuControl == 0x200 && Snapshot.SoftReset == 0 &&
          Snapshot.CgcGate == 0x8 && Snapshot.CgcStatus == 0x04000030 && Snapshot.SuvdCgcGate == 0x2000 &&
          Snapshot.SuvdCgcStatus == 0x11 && Snapshot.LmiControl2 == 0x100 && Snapshot.LmiStatus == 0x240 &&
          Snapshot.McHubReadControl == 0x10001 && Snapshot.McHubWriteControl == 1 &&
          Snapshot.RingControl == 0x1100010C && Snapshot.IbVmid == 5 && Snapshot.RingVmid == 3 &&
          Snapshot.RingBaseLow == 0x40877000 && Snapshot.RingBaseHigh == 0xF &&
          Snapshot.RingReadPointer == 64 && Snapshot.RingWritePointer == 128 &&
          Snapshot.GbAddressConfig == 0x12011003 && Snapshot.UdecAddressConfig == 0x12011001 &&
          Snapshot.UdecDbAddressConfig == 0x12011002 && Snapshot.UdecDbwAddressConfig == 0x12011004);
    Original = Snapshot;

    RegisterProbeReads = 0;
    UvdMmio[0x398] = 0x40000;
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(RegisterProbeReads == 2);

    RegisterProbeReads = 0;
    UvdMmio[0x398] = 0;
    UvdMmio[0x394] |= 0x2;
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(RegisterProbeReads == 2);

    RegisterProbeReads = 0;
    UvdMmio[0x394] &= ~0x2;
    UvdMmio[0x3DAF] = 0;
    UvdMmio[0x878] = UINT32_MAX;
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(RegisterProbeOrder[RegisterProbeReads - 1] == 0x878 &&
          memcmp(&Snapshot, &Original, sizeof(Snapshot)) == 0);

    RegisterProbeReads = 0;
    UvdMmio[0x878] = 1;
    UvdMmio[0x3BD5] = UINT32_MAX;
    CHECK(Ps4UvdReadLiverpoolRegisterSnapshot(0x1002, 0x9923, 0x00710FC0, Mmio, MmioBytes, &Snapshot) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(RegisterProbeReads == RTL_NUMBER_OF(RegisterProbeOrder) &&
          memcmp(&Snapshot, &Original, sizeof(Snapshot)) == 0);
    RegisterProbeActive = FALSE;
}

static void
BeginStopModel(ULONG PreResetResult, ULONG PostResetResult)
{
    StopTestActive = 1;
    StopReads = StopWrites = StallUs = PreDrainReads = PostDrainReads = SrbmStopReads = 0;
    PreHubReads = PostHubReads = 0;
    PreHubStatus = PostHubStatus = 0x3; /* Unrelated GFX traffic must not block UVD stop. */
    IgnoredStopRegister = NULL;
    BeforeReset = PreResetResult;
    AfterReset = PostResetResult;
}

static void
SetStopModel(ULONG PreResetResult, ULONG PostResetResult)
{
    BeginStopModel(PreResetResult, PostResetResult);
    memset(UvdMmio, 0, sizeof(UvdMmio));
    UvdMmio[0x3D40] = 0x27;
    UvdMmio[0x3DA9] = 0x1100010C;
    UvdMmio[0x3D3D] = 0x202;
    UvdMmio[0x3D98] = 0xA00;
    UvdMmio[0x3DAF] = 2;
}

static NTSTATUS
Quiesce(PS4_UVD_DMA_STATE *State)
{
    return Ps4UvdQuiesceLiverpool(0x1002, 0x9923, 0x00710FC0, (volatile UCHAR *)UvdMmio,
                                  sizeof(UvdMmio), State);
}

static void
CheckQuiesce(void)
{
    PS4_UVD_DMA_STATE State = Ps4UvdDmaUnarmed;

    SetStopModel(0x240, 0x3F);
    CHECK(Quiesce(&State) == STATUS_INVALID_DEVICE_STATE);
    State = Ps4UvdDmaArmed;
    CHECK(Ps4UvdQuiesceLiverpool(0x1002, 0x9924, 0x00710FC0, (volatile UCHAR *)UvdMmio,
                                 sizeof(UvdMmio), &State) == STATUS_NOT_SUPPORTED);
    Irql = 2;
    CHECK(Quiesce(&State) == STATUS_INVALID_DEVICE_STATE);
    Irql = PASSIVE_LEVEL;
    CHECK(Ps4UvdQuiesceLiverpool(0x1002, 0x9923, 0x00710FC0, (volatile UCHAR *)UvdMmio,
                                 (0x3DAFUL + 1) * sizeof(ULONG) - 1, &State) == STATUS_INVALID_PARAMETER);
    CHECK(State == Ps4UvdDmaArmed && StopReads == 0 && StopWrites == 0);

    CHECK(Quiesce(&State) == STATUS_SUCCESS && State == Ps4UvdDmaStopped);
    CHECK(PreDrainReads == 2 && PostDrainReads == 2 && SrbmStopReads == 1 && StallUs == 20 && StopWrites == 6);
    CHECK(PreHubReads == 1 && PostHubReads == 1);
    CHECK(UvdMmio[0x3D40] == 0x21 && UvdMmio[0x3DA9] == 0x1101010C &&
          UvdMmio[0x3D3D] == 0x302 && UvdMmio[0x3D98] == 0x800 && UvdMmio[0x3DAF] == 0);
    CHECK(Quiesce(&State) == STATUS_SUCCESS && StopWrites == 6);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    UvdMmio[0x394] = 0x2;
    CHECK(Quiesce(&State) == STATUS_IO_TIMEOUT && State == Ps4UvdDmaStopUnproven);
    CHECK(PreDrainReads == 2 && PostDrainReads == 2 && SrbmStopReads != 0 && StopWrites == 6);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    PreHubStatus = 0x400;
    CHECK(Quiesce(&State) == STATUS_IO_TIMEOUT && State == Ps4UvdDmaStopUnproven);
    CHECK(PreHubReads > 1 && PostHubReads == 0 && StopWrites == 4);
    PreHubStatus = 0;
    CHECK(Quiesce(&State) == STATUS_INVALID_DEVICE_STATE && StopWrites == 4);

    SetStopModel(0x40, 0x3F);
    State = Ps4UvdDmaArmed;
    CHECK(Quiesce(&State) == STATUS_IO_TIMEOUT && State == Ps4UvdDmaStopUnproven);
    CHECK(StopWrites == 4 && PostDrainReads == 0 && StallUs == 100000 && UvdMmio[0x3D98] == 0xA00);
    BeforeReset = 0x240;
    CHECK(Quiesce(&State) == STATUS_INVALID_DEVICE_STATE && StopWrites == 4);

    SetStopModel(0x240, 0x3E);
    State = Ps4UvdDmaArmed;
    CHECK(Quiesce(&State) == STATUS_IO_TIMEOUT && State == Ps4UvdDmaStopUnproven);
    CHECK(StopWrites == 4 && StallUs == 100010 && UvdMmio[0x3D98] == 0xA00);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    IgnoredStopRegister = &UvdMmio[0x3DA0];
    CHECK(Quiesce(&State) == STATUS_IO_DEVICE_ERROR && State == Ps4UvdDmaStopUnproven);
    CHECK(StopWrites == 4 && PostDrainReads == 0 && UvdMmio[0x3DA0] == 0);

    SetStopModel(UINT32_MAX, 0x3F);
    State = Ps4UvdDmaArmed;
    CHECK(Quiesce(&State) == STATUS_DEVICE_NOT_READY && State == Ps4UvdDmaStopUnproven);
    CHECK(StopWrites == 3 && PostDrainReads == 0 && UvdMmio[0x3D98] == 0xA00);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    UvdMmio[0x3D3D] = UINT32_MAX;
    CHECK(Quiesce(&State) == STATUS_DEVICE_NOT_READY && State == Ps4UvdDmaStopUnproven);
    CHECK(StopWrites == 0 && StallUs == 0);
    StopTestActive = 0;
}

static void
CheckSrbmResetProbe(void)
{
    const ULONG Signature = 0x00710FC0;
    CHECK(Ps4UvdProbeLiverpoolSrbmReset(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8,
                                       Ps4UvdDmaDrainRequired) == STATUS_INVALID_DEVICE_STATE);
    StopTestActive = SrbmPulseActive = TRUE;
    StopPortIndex = 0xE60;
    UvdMmio[0x398] = 0x20;
    UvdMmio[0x394] = 0;
    UvdMmio[0x847] = 0x800;
    SrbmPulseWrites = 0;
    CHECK(Ps4UvdProbeLiverpoolSrbmReset(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8,
                                       Ps4UvdDmaStopped) == STATUS_INVALID_DEVICE_STATE);
    CHECK(SrbmPulseWrites == 0 && UvdMmio[0x398] == 0x20 && StopPortIndex == 0xE60 && !StopPortLocked);
    UvdMmio[0x847] = 0x100; /* Other clients do not count as UVD. */
    for (ULONG Failure = 0; Failure <= 1; ++Failure)
    {
        SrbmPulseWrites = 0;
        SrbmPulseDropAssert = Failure != 0;
        CHECK(Ps4UvdProbeLiverpoolSrbmReset(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8,
                                           Ps4UvdDmaStopped) ==
              (Failure ? STATUS_IO_DEVICE_ERROR : STATUS_SUCCESS));
        CHECK(SrbmPulseWrites == 2 && UvdMmio[0x398] == 0x20 && StopPortIndex == 0xE60 && !StopPortLocked);
    }
    const PS4_UVD_BOOT_BUFFERS Owner = {.Gmc = &BootGmc, .DmaState = Ps4UvdDmaDrainRequired};
    BootGmc.PciDeviceId = 0x9923;
    SrbmPulseBlocked = TRUE;
    SrbmPulseDropAssert = FALSE;
    UvdMmio[0x3DA4] = 0;
    UvdMmio[0x3DBD] = 0;
    UvdMmio[0x394] = 0x80000;
    UvdMmio[0x3DA9] = 0x10000;
    for (ULONG Drop = 0; Drop <= 1; ++Drop)
    {
        SrbmPulseWrites = 0;
        SrbmPulseDropsBatch = Drop != 0;
        UvdMmio[0x3DA5] = 64;
        CHECK(Ps4UvdProbeLiverpoolSrbmBlocked(0x1002, Signature, TEST_UVD_IO_BASE, 8, &Owner) ==
              (Drop ? STATUS_SUCCESS : STATUS_IO_DEVICE_ERROR));
        CHECK(SrbmPulseWrites == 2 && UvdMmio[0x398] == 0x20 &&
              Owner.DmaState == Ps4UvdDmaDrainRequired && StopPortIndex == 0xE60 && !StopPortLocked);
    }
    SrbmPulseBlocked = FALSE;
    StopTestActive = SrbmPulseActive = FALSE;
}

static void
CheckSrbmTraffic(void)
{
    PS4_UVD_BOOT_BUFFERS Owner = {.Gmc = &BootGmc, .DmaState = Ps4UvdDmaDrainRequired};
    ULONG Fence = 1;
    UCHAR Target[256] = {0}, Dpb[512] = {0}, Upload[1024] = {0};
    const PS4_GPU_ALLOC Buffers[] = {
        {.CpuVa = Target, .Size = sizeof(Target)}, {.CpuVa = Dpb, .Size = sizeof(Dpb)},
        {.CpuVa = Upload, .Size = sizeof(Upload)}
    };
    BootGmc.MmioBase = (volatile UCHAR *)UvdMmio;
    UvdMmio[0x398] = 0x20;
    SrbmPulseWrites = 0;
    SrbmTrafficActive = TRUE;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_DEVICE_NOT_READY);
    CHECK(SrbmPulseWrites == 0 && UvdMmio[0x398] == 0x20);
    Fence = 0;
    SrbmTrafficRacingFence = &Fence;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_DEVICE_NOT_READY);
    CHECK(Fence == 1 && SrbmPulseWrites == 0);
    SrbmTrafficRacingFence = NULL;
    Fence = 0;
    SrbmTrafficWindows = 0;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_CANCELLED);
    CHECK(SrbmTrafficWindows == 3);
    CHECK(SrbmPulseWrites == 2 && UvdMmio[0x398] == 0x20 && Owner.DmaState == Ps4UvdDmaDrainRequired);
    SrbmPulseWrites = 0;
    SrbmTrafficAfterReset = 0x800;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_IO_TIMEOUT);
    CHECK(SrbmPulseWrites == 2 && UvdMmio[0x398] == 0x20 && Owner.DmaState == Ps4UvdDmaDrainRequired);
    SrbmTrafficAfterReset = 0;
    SrbmPulseWrites = 0;
    SrbmTrafficAfterRestore = 0x400;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_IO_DEVICE_ERROR);
    CHECK(SrbmPulseWrites == 2 && Owner.DmaState == Ps4UvdDmaDrainRequired);
    SrbmTrafficAfterRestore = 0;
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(Buffers); ++Index)
    {
        SrbmPulseWrites = 0;
        SrbmTrafficWindows = 0;
        SrbmTrafficLateWrite = (UCHAR *)Buffers[Index].CpuVa + Buffers[Index].Size - 1;
        CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_IO_DEVICE_ERROR);
        CHECK(SrbmTrafficWindows == 3 && SrbmPulseWrites == 2 && Owner.DmaState == Ps4UvdDmaDrainRequired && Fence == 0);
    }
    SrbmTrafficLateWrite = NULL;
    SrbmPulseWrites = 0;
    SrbmTrafficAfterRestore = UINT32_MAX;
    CHECK(Ps4UvdProbeResetDuringWrite(&Owner, &Fence, Buffers, Buffers + 1, Buffers + 2) == STATUS_DEVICE_NOT_READY);
    CHECK(SrbmPulseWrites == 2 && Owner.DmaState == Ps4UvdDmaDrainRequired);
    SrbmTrafficAfterRestore = 0;
    SrbmTrafficActive = FALSE;
    BootGmc.MmioBase = NULL;
}

static void
CheckQuiesceViaIo(void)
{
    const ULONG SavedIndex = 0xE60;
    PS4_UVD_DMA_STATE State = Ps4UvdDmaArmed;
    ULONG SrbmStatus, SrbmReset;

    SetStopModel(0x240, 0x3F);
    StopPortIndex = SavedIndex;
    UvdMmio[0x394] = 0x20080040;
    CHECK(Ps4UvdReadLiverpoolSrbmViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8,
                                      &SrbmStatus, &SrbmReset) == STATUS_SUCCESS);
    CHECK(SrbmStatus == 0x20080040 && SrbmReset == 0 && StopPortIndex == SavedIndex && !StopPortLocked);
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 7, NULL, 0, &State) ==
          STATUS_INVALID_PARAMETER);
    CHECK(State == Ps4UvdDmaArmed && StopReads == 0 && StopWrites == 0);
    UvdMmio[0x394] = 0x20000040;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_SUCCESS);
    CHECK(State == Ps4UvdDmaStopped && !StopPortLocked && StopPortIndex == SavedIndex && StopWrites == 6);
    CHECK(PreHubReads == 1 && PostHubReads == 1);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaDrainRequired;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, 0, 0,
                                    (volatile UCHAR *)UvdMmio, sizeof(UvdMmio), &State) == STATUS_SUCCESS);
    CHECK(State == Ps4UvdDmaStopped && StopPortIndex == SavedIndex && StopWrites == 6);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaDrainRequired;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8,
                                    (volatile UCHAR *)UvdMmio, 8, &State) == STATUS_SUCCESS);
    CHECK(State == Ps4UvdDmaStopped && StopPortIndex == SavedIndex && StopWrites == 6);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    PostHubStatus = 0x800;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_IO_TIMEOUT);
    CHECK(State == Ps4UvdDmaStopUnproven && PostHubReads > 1 && !StopPortLocked && StopPortIndex == SavedIndex);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    PostHubStatus = UINT32_MAX;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(State == Ps4UvdDmaStopUnproven && PostHubReads == 1 && !StopPortLocked && StopPortIndex == SavedIndex);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    UvdMmio[0x394] = UINT32_MAX;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(State == Ps4UvdDmaStopUnproven && SrbmStopReads == 1 && !StopPortLocked && StopPortIndex == SavedIndex);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    IgnoredStopPortIndex = 0x3D40 * 4;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(State == Ps4UvdDmaStopUnproven && StopPortIndex == SavedIndex && StopWrites == 0);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    IgnoredStopPortIndex = 0x3D40 * 4;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8,
                                    (volatile UCHAR *)UvdMmio, sizeof(UvdMmio), &State) == STATUS_SUCCESS);
    CHECK(State == Ps4UvdDmaStopped && !StopPortLocked && StopPortIndex == SavedIndex && StopWrites == 6);

    SetStopModel(0x240, 0x3F);
    State = Ps4UvdDmaArmed;
    IgnoredStopPortIndex = SavedIndex;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8, NULL, 0, &State) ==
          STATUS_DEVICE_NOT_READY);
    CHECK(State == Ps4UvdDmaStopUnproven && !StopPortLocked && StopWrites == 0);

    SetStopModel(0x40, 0x3F);
    State = Ps4UvdDmaDrainRequired;
    StopPortIndex = SavedIndex;
    IgnoredStopPortIndex = 0;
    CHECK(Ps4UvdQuiesceLiverpoolViaIo(0x1002, 0x9923, 0x00710FC0, TEST_UVD_IO_BASE, 8,
                                    (volatile UCHAR *)UvdMmio, sizeof(UvdMmio), &State) ==
          STATUS_IO_TIMEOUT);
    CHECK(State == Ps4UvdDmaStopUnproven && !StopPortLocked && StopPortIndex == SavedIndex && StopWrites == 4);
    StopTestActive = FALSE;
}

static void
CheckNops(const ULONG *Words, size_t Count)
{
    for (size_t Index = 0; Index < Count; ++Index)
        CHECK(Words[Index] == ((Index % 2) ? 0 : 0x3BFF));
}

static void
CheckRingEcho(void)
{
    ULONG Ring[1024];
    ULONG Next = 0xDEAD;
    PS4_UVD_RING_BATCH Batch;

    CHECK(Ps4UvdBuildLiverpoolEcho(0x7E5591, &Batch) == STATUS_SUCCESS);
    CHECK(Batch.Words[0] == 0x3DBD && Batch.Words[1] == 0x7E5591);
    CheckNops(Batch.Words + 2, 62);

    memset(Ring, 0xA5, sizeof(Ring));
    CHECK(Ps4UvdStageLiverpoolBatch(&Batch, Ring, 1024, 0, 960, &Next) == STATUS_DEVICE_BUSY);
    CHECK(Ps4UvdStageLiverpoolBatch(&Batch, Ring, 1024, UINT32_MAX, 960, &Next) ==
          STATUS_INVALID_PARAMETER);
    CHECK(Ps4UvdStageLiverpoolBatch(&Batch, Ring, 1024, 1, 958, &Next) ==
          STATUS_INVALID_PARAMETER);
    CHECK(Next == 0xDEAD);
    for (size_t Index = 0; Index < 1024; ++Index)
        CHECK(Ring[Index] == 0xA5A5A5A5);

    CHECK(Ps4UvdStageLiverpoolBatch(&Batch, Ring, 1024, 1, 960, &Next) == STATUS_SUCCESS);
    CHECK(Next == 0);
    for (size_t Index = 0; Index < 960; ++Index)
        CHECK(Ring[Index] == 0xA5A5A5A5);
    CHECK(memcmp(Ring + 960, &Batch, sizeof(Batch)) == 0);
}

static void
CheckAliasEchoPages(void)
{
    ULONG Rings[2][PS4_UVD_LIVERPOOL_RING_DWORDS];

    memset(Rings, 0xA5, sizeof(Rings));
    PreparingAliasEcho = TRUE;
    const NTSTATUS Status = Ps4UvdPrepareLiverpoolAliasEchoPages(Rings);
    PreparingAliasEcho = FALSE;
    CHECK(Status == STATUS_SUCCESS && AliasEchoBarriers == 2);
    for (ULONG Page = 0; Page < 2; ++Page)
    {
        for (ULONG Phase = 0; Phase < 2; ++Phase)
        {
            const ULONG *Batch = Rings[Page] + Phase * 64;
            CHECK(Batch[0] == 0x3DBD && Batch[1] == 0x7E5591 + Page * 2 + Phase);
            CheckNops(Batch + 2, 62);
        }
        CheckNops(Rings[Page] + 128, PS4_UVD_LIVERPOOL_RING_DWORDS - 128);
    }
    CHECK(Ps4UvdPrepareLiverpoolAliasEchoPages(NULL) == STATUS_INVALID_PARAMETER);
}

static void
CheckH264Session(void)
{
    static const ULONG CreateWords[1024] = {0xDE4, 0, 0x40, 0, 0, 0, 0, 320, 192, 0, 2357760};
    static const ULONG DestroyWords[1024] = {0xDE4, 2, 0x40};
    static const ULONG IbWords[] = {0x3BC4, 0x12345000, 0x3BC5, 0x23, 0x3BC3, 0};
    static const ULONG RingWords[] =
    {
        0x3C67, 0x12341000, 0x3C66, 0x45, 0x3DA2, 16, 0x3DBD, 0x5D9143A2,
        0x3BC4, 0x89AB0004, 0x3BC5, 0x67, 0x3BC3, 0x80000000, 0x3D7F, 0
    };
    const PS4_UVD_COMMAND_BUFFERS Buffers =
    {
        .Message = {UINT64_C(0x2312345000), 4096},
        .IndirectBuffer = {UINT64_C(0x4512341000), 64},
        .Fence = {UINT64_C(0x6789AB0004), 4}
    };
    const PS4_UVD_H264_SESSION ValidSession =
    {
        .Handle = 0x40, .CodedWidth = 320, .CodedHeight = 192,
        .Dpb = {UINT64_C(0x4334000000), 2359296}
    };
    PS4_UVD_H264_SESSION Session = ValidSession;
    PS4_UVD_SESSION_COMMAND Command;

    memset(&Command, 0xA5, sizeof(Command));
    CHECK(Ps4UvdBuildLiverpoolH264Session((PS4_UVD_SESSION_OP)1, &Session, &Buffers, 1, &Command) ==
          STATUS_INVALID_PARAMETER);
    Session.Handle = 0;
    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionCreate, &Session, &Buffers, 1, &Command) ==
          STATUS_INVALID_PARAMETER);
    Session = ValidSession;
    Session.CodedHeight = 180;
    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionCreate, &Session, &Buffers, 1, &Command) ==
          STATUS_INVALID_PARAMETER);
    Session = ValidSession;
    Session.Dpb.Bytes = 2357759;
    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionCreate, &Session, &Buffers, 1, &Command) ==
          STATUS_BUFFER_TOO_SMALL);
    Session = ValidSession;
    Session.Dpb.McAddress = (UINT64_C(1) << 40) - PAGE_SIZE;
    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionCreate, &Session, &Buffers, 1, &Command) ==
          STATUS_INVALID_ADDRESS);
    Session.Dpb.McAddress = Buffers.Message.McAddress;
    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionDestroy, &Session, &Buffers, 1, &Command) ==
          STATUS_INVALID_ADDRESS);
    for (size_t Index = 0; Index < sizeof(Command); ++Index)
        CHECK(((const UCHAR *)&Command)[Index] == 0xA5);

    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionCreate, &ValidSession, &Buffers, 0x5D9143A2, &Command) ==
          STATUS_SUCCESS);
    CHECK(memcmp(Command.Message, CreateWords, sizeof(CreateWords)) == 0);
    CHECK(memcmp(Command.IndirectBuffer, IbWords, sizeof(IbWords)) == 0);
    CheckNops(Command.IndirectBuffer + RTL_NUMBER_OF(IbWords), 10);
    CHECK(memcmp(Command.Batch.Words, RingWords, sizeof(RingWords)) == 0);
    CheckNops(Command.Batch.Words + RTL_NUMBER_OF(RingWords), 48);

    CHECK(Ps4UvdBuildLiverpoolH264Session(Ps4UvdSessionDestroy, &ValidSession, &Buffers, 0x5D9143A3, &Command) ==
          STATUS_SUCCESS);
    CHECK(memcmp(Command.Message, DestroyWords, sizeof(DestroyWords)) == 0);
    CHECK(Command.Batch.Words[7] == 0x5D9143A3);
}

static void
CheckH264Decode(void)
{
    static const ULONG ExpectedMessage[1024] =
    {
        [0] = 0xDE4, [1] = 1, [2] = 0x40, [3] = 17, [5] = 1,
        [6] = 320, [7] = 192, [9] = 2357760, [13] = 320, [22] = 256,
        [28] = 512, [34] = 98304, [35] = 98304,
        [56] = 1, [57] = 31, [58] = 5, [59] = 0x168,
        [60] = 0x04000001, [61] = 0x00040700, [62] = 0x03FE00FA, [63] = 0x01030000,
        [65] = 0x10000000, [88] = 0x37000000, [89] = 0x16000000, [120] = 0x2E000000,
        [121] = 137, [122] = 136, [137] = 130, [138] = UINT32_C(0xFFFFFFFD), [139] = 4,
        [140] = UINT32_C(0xFFFFFFF7), [171] = 12, [172] = 137, [824] = 1
    };
    static const ULONG ExpectedIb[] =
    {
        0x3BC4, 0x12000000, 0x3BC5, 0x21, 0x3BC3, 0,
        0x3BC4, 0x34000000, 0x3BC5, 0x43, 0x3BC3, 2,
        0x3BC4, 0x56000000, 0x3BC5, 0x65, 0x3BC3, 0x200,
        0x3BC4, 0x78000000, 0x3BC5, 0x87, 0x3BC3, 4,
        0x3BC4, 0x12001000, 0x3BC5, 0x21, 0x3BC3, 6, 0x3BC6, 1
    };
    static const ULONG ExpectedBatch[] =
    {
        0x3C67, 0x9A000000, 0x3C66, 0xA9, 0x3DA2, 32, 0x3DBD, 0xA7C1,
        0x3BC4, 0xBC000004, 0x3BC5, 0xCB, 0x3BC3, 0x80000000, 0x3D7F, 0
    };
    PS4_UVD_H264_PICTURE Picture =
    {
        .CodedWidth = 320, .CodedHeight = 192, .BitstreamBytes = 129,
        .ProfileIdc = 77, .LevelIdc = 31, .Log2MaxFrameNumMinus4 = 4, .Log2MaxPocLsbMinus4 = 7,
        .Direct8x8Inference = TRUE, .PpsFlags = 0x168,
        .InitQpMinus26 = -6, .ChromaQpOffset = -2, .SecondChromaQpOffset = 3,
        .NumRefFrames = 4, .NumRefIdxL0Minus1 = 3, .NumRefIdxL1Minus1 = 1,
        .Scaling4x4 = {[0][3] = 16, [5][15] = 55}, .Scaling8x8 = {[0][3] = 22, [1][63] = 46},
        .FrameNum = 137, .RefFrameNum = {136, [15] = 130}, .Poc = {-3, 4},
        .RefPoc = {{-9, 0}, [15][1] = 12}
    };
    const PS4_UVD_H264_SESSION ValidSession =
    {
        .Handle = 0x40, .CodedWidth = 320, .CodedHeight = 192,
        .Dpb = {UINT64_C(0x4334000000), 2359296}
    };
    const PS4_UVD_H264_BUFFERS ValidBuffers =
    {
        .Command = {
            .Message = {UINT64_C(0x2112000000), 6144},
            .IndirectBuffer = {UINT64_C(0xA99A000000), 128},
            .Fence = {UINT64_C(0xCBBC000004), 4}
        },
        .Bitstream = {UINT64_C(0x6556000000), 256},
        .Target = {UINT64_C(0x8778000000), 147456}
    };
    PS4_UVD_H264_SESSION Session = ValidSession;
    PS4_UVD_H264_BUFFERS Buffers = ValidBuffers;
    PS4_UVD_H264_DECODE Decode;
    PS4_UVD_H264_LAYOUT Layout;
    const ULONG Feedback = 17, Fence = 0xA7C1;

    CHECK(Ps4UvdGetLiverpoolH264Layout(320, 192, 129, &Layout) == STATUS_SUCCESS);
    CHECK(Layout.DpbBytes == 2357760 && Layout.PaddedBitstreamBytes == 256 && Layout.TargetPitch == 512 &&
          Layout.TargetChromaOffset == 98304 && Layout.TargetBytes == 147456);
    CHECK(Ps4UvdGetLiverpoolH264Layout(16, 16, 128, &Layout) == STATUS_SUCCESS);
    CHECK(Layout.DpbBytes == 24000 && Layout.PaddedBitstreamBytes == 128 && Layout.TargetBytes == 12288);
    CHECK(Ps4UvdGetLiverpoolH264Layout(320, 180, 129, &Layout) == STATUS_INVALID_PARAMETER);
    CHECK(Ps4UvdGetLiverpoolH264Layout(4112, 192, 129, &Layout) == STATUS_INVALID_PARAMETER);
    CHECK(Ps4UvdGetLiverpoolH264Layout(320, 192, UINT32_MAX, &Layout) == STATUS_INVALID_PARAMETER);

    CHECK(Ps4UvdVideoDimensionsSupported(320, 180, FALSE));
    CHECK(Ps4UvdVideoDimensionsSupported(320, 192, FALSE));
    CHECK(!Ps4UvdVideoDimensionsSupported(1280, 720, FALSE));
    CHECK(Ps4UvdVideoDimensionsSupported(1280, 720, TRUE));
    CHECK(Ps4UvdVideoDimensionsSupported(1920, 1080, TRUE));
    CHECK(Ps4UvdVideoCodedDimensionsSupported(1920, 1088));
    CHECK(!Ps4UvdVideoCodedDimensionsSupported(1920, 1080));
    CHECK(!Ps4UvdVideoCodedDimensionsSupported(1936, 1088));
    CHECK(!Ps4UvdVideoCodedDimensionsSupported(1920, 1104));
    CHECK(!Ps4UvdVideoDimensionsSupported(1919, 1080, TRUE));
    CHECK(!Ps4UvdVideoDimensionsSupported(0, 1080, TRUE));
    CHECK(Ps4UvdGetLiverpoolH264Layout(1920, 1088, PS4_UVD_H264_MAX_TRANSFER_BYTES, &Layout) == STATUS_SUCCESS);
    CHECK(Layout.DpbBytes == 80163840 && Layout.TargetPitch == 2048 &&
          Layout.TargetChromaOffset == 2228224 && Layout.TargetBytes == 3342336 &&
          Layout.PaddedBitstreamBytes == PS4_UVD_H264_MAX_TRANSFER_BYTES);

    memset(&Decode, 0xA5, sizeof(Decode));
    Buffers.Bitstream.Bytes = 255;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &Buffers, Feedback, Fence, &Decode) ==
          STATUS_BUFFER_TOO_SMALL);
    Buffers = ValidBuffers;
    Session.Dpb.Bytes = 2357759;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &Buffers, Feedback, Fence, &Decode) ==
          STATUS_BUFFER_TOO_SMALL);
    Session = ValidSession;
    Buffers.Command.Fence.McAddress = Buffers.Command.Message.McAddress + 4096;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &Buffers, Feedback, Fence, &Decode) ==
          STATUS_INVALID_ADDRESS);
    Buffers = ValidBuffers;
    Buffers.Target.McAddress = (UINT64_C(1) << 40) - PAGE_SIZE;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &Buffers, Feedback, Fence, &Decode) ==
          STATUS_INVALID_ADDRESS);
    Picture.NumRefFrames = 17;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &ValidBuffers, Feedback, Fence, &Decode) ==
          STATUS_INVALID_PARAMETER);
    Picture.NumRefFrames = 4;
    Picture.ProfileIdc = 66;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &ValidBuffers, Feedback, Fence, &Decode) ==
          STATUS_INVALID_PARAMETER);
    Picture.ProfileIdc = 77;
    Picture.CodedHeight = 176;
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &ValidBuffers, Feedback, Fence, &Decode) ==
          STATUS_INVALID_PARAMETER);
    Picture.CodedHeight = 192;
    for (size_t Byte = 0; Byte < sizeof(Decode); ++Byte)
        CHECK(((const UCHAR *)&Decode)[Byte] == 0xA5);

    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &ValidBuffers, Feedback, Fence, &Decode) ==
          STATUS_SUCCESS);
    CHECK(memcmp(Decode.Message, ExpectedMessage, sizeof(ExpectedMessage)) == 0);
    CHECK(memcmp(Decode.IndirectBuffer, ExpectedIb, sizeof(ExpectedIb)) == 0);
    CHECK(memcmp(Decode.Batch.Words, ExpectedBatch, sizeof(ExpectedBatch)) == 0);
    CheckNops(Decode.Batch.Words + RTL_NUMBER_OF(ExpectedBatch), 48);
    CHECK(Decode.Feedback[0] == 2048);
    for (size_t Index = 1; Index < RTL_NUMBER_OF(Decode.Feedback); ++Index)
        CHECK(Decode.Feedback[Index] == 0);

    static ULONG UploadWords[(2 * PAGE_SIZE + 256) / sizeof(ULONG) + 1];
    UCHAR *UploadBytes = (UCHAR *)UploadWords;
    const UCHAR Slice[129] = {[2] = 1, [3] = 0x41, [4] = 0xF1, [5] = 0x3F, [6] = 0xF4, [128] = 0x80};
    PS4_GPU_ALLOC Upload = {
        .Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .CpuVaMapped = TRUE,
        .CpuVa = UploadWords, .GpuMcAddr = UINT64_C(0x2112000000),
        .Size = sizeof(UploadWords) - sizeof(ULONG) - 1
    };

    memset(UploadWords, 0xA5, sizeof(UploadWords));
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, Slice, sizeof(Slice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_BUFFER_TOO_SMALL);
    ++Upload.Size;
    PS4_UVD_BUFFER_RANGE Target = {Upload.GpuMcAddr + 2 * PAGE_SIZE, ValidBuffers.Target.Bytes};
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, Slice, sizeof(Slice), &Upload,
                                       &Target, Feedback, Fence, &Decode) == STATUS_INVALID_ADDRESS);
    UCHAR InvalidSlice[sizeof(Slice)];
    memcpy(InvalidSlice, Slice, sizeof(Slice));
    InvalidSlice[2] = 2;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, InvalidSlice, sizeof(InvalidSlice), &Upload,
                                        &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    InvalidSlice[2] = 1;
    InvalidSlice[3] = 0x67;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, InvalidSlice, sizeof(InvalidSlice), &Upload,
                                        &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    InvalidSlice[3] = 0x41;
    InvalidSlice[sizeof(InvalidSlice) - 3] = 1;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, InvalidSlice, sizeof(InvalidSlice), &Upload,
                                        &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    for (size_t Byte = 0; Byte < sizeof(UploadWords); ++Byte)
        CHECK(UploadBytes[Byte] == 0xA5);

    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, Slice, sizeof(Slice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_SUCCESS);
    CHECK(memcmp(UploadBytes, ExpectedMessage, sizeof(ExpectedMessage)) == 0);
    CHECK(UploadWords[1024] == 2048 && UploadWords[1025] == 0 && UploadWords[1568] == 0);
    CHECK(UploadWords[1537] == 0x12000000 && UploadWords[1549] == 0x12002000 &&
          UploadWords[1561] == 0x12001000);
    CHECK(Decode.Batch.Words[1] == 0x12001800 && Decode.Batch.Words[7] == Fence &&
          Decode.Batch.Words[9] == 0x12001880);
    CHECK(memcmp(UploadBytes + 8192, Slice, sizeof(Slice)) == 0);
    for (size_t Byte = 8192 + sizeof(Slice); Byte < 8192 + 256; ++Byte)
        CHECK(UploadBytes[Byte] == 0);
    CHECK(UploadWords[1569] == 0xA5A5A5A5 && UploadWords[2047] == 0xA5A5A5A5 &&
          UploadWords[2112] == 0xA5A5A5A5);

    UCHAR MultiSlice[] = {0, 0, 1, 0x41, 0xF1, 0x3F, 0xF4, 0, 0, 0, 1, 0x41, 0x5C, 0x4F, 0xFD, 0x40};
    Picture.BitstreamBytes = sizeof(MultiSlice);
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_SUCCESS);
    CHECK(memcmp(UploadBytes + 8192, MultiSlice, sizeof(MultiSlice)) == 0);
    MultiSlice[12] = 0xF1;
    MultiSlice[13] = 0x3F;
    MultiSlice[14] = 0xF4;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    MultiSlice[12] = 0x5C;
    MultiSlice[13] = 0x47;
    MultiSlice[14] = 0xFD;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    MultiSlice[12] = 0x55;
    MultiSlice[13] = 0x13;
    MultiSlice[14] = 0xFF;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    MultiSlice[12] = 0x5C;
    MultiSlice[13] = 0x4F;
    MultiSlice[14] = 0xFC;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    MultiSlice[14] = 0xFD;
    MultiSlice[11] = 0x01;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);
    MultiSlice[11] = 0x41;
    MultiSlice[12] = 0;
    CHECK(Ps4UvdStageLiverpoolH264Decode(&Session, &Picture, MultiSlice, sizeof(MultiSlice), &Upload,
                                       &ValidBuffers.Target, Feedback, Fence, &Decode) == STATUS_INVALID_PARAMETER);

    Picture = (PS4_UVD_H264_PICTURE){
        .CodedWidth = 320, .CodedHeight = 192, .BitstreamBytes = 128, .ProfileIdc = 66, .LevelIdc = 13,
        .PocType = 2, .PpsFlags = 8
    };
    Buffers = ValidBuffers;
    Buffers.Bitstream = (PS4_UVD_BUFFER_RANGE){UINT64_C(0x6556000000), 128};
    CHECK(Ps4UvdBuildLiverpoolH264Decode(&Session, &Picture, &Buffers, Feedback + 1, Fence + 1, &Decode) ==
          STATUS_SUCCESS);
    CHECK(Decode.Message[3] == Feedback + 1 && Decode.Message[22] == 128 &&
          Decode.Message[56] == 0 && Decode.Message[61] == 2 &&
          Decode.Message[138] == 0 && Decode.Message[172] == 0 && Decode.Batch.Words[7] == Fence + 1);
}

static void
CheckVcpuImage(void)
{
    CHECK(memcmp(Vcpu, Firmware + 256, 313912) == 0);
    for (size_t Byte = 313912; Byte < sizeof(Vcpu) - 1; ++Byte)
        CHECK(Vcpu[Byte] == 0);
    CHECK(Vcpu[sizeof(Vcpu) - 1] == 0xA5);
}

static void
CheckStaging(void)
{
    memset(Vcpu, 0xA5, sizeof(Vcpu));
    CHECK(Ps4UvdPrepareLiverpoolVcpu(Firmware, sizeof(Firmware), Vcpu, sizeof(Vcpu)) == STATUS_SUCCESS);
    CheckVcpuImage();
}

static void
BeginEchoModel(PS4_UVD_BOOT_BUFFERS *Buffers, ECHO_MODE Mode)
{
    EchoMode = Mode;
    EchoOwner = Buffers;
    EchoReads = EchoWrites = StallUs = 0;
    DmaBarrier = HdpFlushed = FALSE;
}

static void
SetEchoModel(PS4_UVD_BOOT_BUFFERS *Buffers, ECHO_MODE Mode)
{
    BeginEchoModel(Buffers, Mode);
    memset(UvdMmio, 0, sizeof(UvdMmio));
    BootGmc.MmioBase = (volatile UCHAR *)UvdMmio;
    BootGmc.MmioLength = sizeof(UvdMmio);
    Buffers->DmaState = Ps4UvdDmaArmed;
    UvdMmio[0x3DAF] = 2;
    UvdMmio[0x3D98] = 0x200;
    UvdMmio[0x3DA9] = 0x0100010C;
    UvdMmio[0x3C69] = (ULONG)Buffers->Ring.GpuMcAddr;
    UvdMmio[0x3C68] = (ULONG)(Buffers->Ring.GpuMcAddr >> 32);
    UvdMmio[0x3DA4] = UvdMmio[0x3DA5] = 960;
    UvdMmio[0x3DBD] = 0x7E5591;
}

static void
StopEchoModel(PS4_UVD_BOOT_BUFFERS *Buffers)
{
    EchoMode = EchoOff;
    SetStopModel(0x240, 0x3F);
    CHECK(Quiesce(&Buffers->DmaState) == STATUS_SUCCESS && Buffers->DmaState == Ps4UvdDmaStopped);
    StopTestActive = FALSE;
}

static void
CheckHardwareEcho(PS4_UVD_BOOT_BUFFERS *Buffers)
{
    static const struct
    {
        ECHO_MODE Mode;
        NTSTATUS Result;
        ULONG WaitUs;
    } Failures[] =
    {
        {EchoRptrOnly, STATUS_IO_TIMEOUT, 10000},
        {EchoContextOnly, STATUS_IO_TIMEOUT, 10000},
        {EchoIgnoreWrite, STATUS_IO_DEVICE_ERROR, 0},
        {EchoLostMmio, STATUS_IO_DEVICE_ERROR, 10}
    };
    const ULONG Signature = 0x00710FC0;
    ULONG *RingTail = BootRing + 960;

    SetEchoModel(Buffers, EchoComplete);
    Buffers->DmaState = Ps4UvdDmaUnarmed;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
    Buffers->DmaState = Ps4UvdDmaArmed;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, 0x00710F20, Buffers) == STATUS_NOT_SUPPORTED);
    --BootGmc.MmioLength;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_PARAMETER);
    ++BootGmc.MmioLength;
    CHECK(EchoReads == 0);

    UvdMmio[0x3DAF] = UINT32_MAX;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_DEVICE_NOT_READY);
    UvdMmio[0x3DAF] = 2;
    ++UvdMmio[0x3C68];
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
    --UvdMmio[0x3C68];
    UvdMmio[0x3DA9] ^= 0x01000000;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
    UvdMmio[0x3DA9] ^= 0x01000000;
    UvdMmio[0x3DA9] |= 0x10000000;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
    UvdMmio[0x3DA9] &= ~0x10000000;
    UvdMmio[0x3DA4] = 0;
    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
    UvdMmio[0x3DA4] = 960;
    CHECK(EchoWrites == 0 && !HdpFlushed && Buffers->DmaState == Ps4UvdDmaArmed);
    CheckNops(BootRing, 1024);

    CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_SUCCESS);
    CHECK(EchoWrites == 1 && HdpFlushed && StallUs == 10);
    CHECK(EchoToken == 0x7E5592 && UvdMmio[0x3DA4] == 0 && UvdMmio[0x3DA5] == 0);
    CHECK(Buffers->DmaState == Ps4UvdDmaArmed && RingTail[0] == 0x3DBD && RingTail[1] == EchoToken);
    CheckNops(BootRing, 960);
    CheckNops(RingTail + 2, 62);
    CHECK(BootRing[1024] == 0xA5A5A5A5);
    StopEchoModel(Buffers);

    for (size_t Index = 0; Index < RTL_NUMBER_OF(Failures); ++Index)
    {
        ULONG Reads;

        SetEchoModel(Buffers, Failures[Index].Mode);
        CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == Failures[Index].Result);
        CHECK(EchoWrites == 1 && StallUs == Failures[Index].WaitUs);
        CHECK(Buffers->DmaState == Ps4UvdDmaDrainRequired);
        CHECK(Ps4UvdReleaseLiverpoolBootBuffers(Buffers) == STATUS_INVALID_DEVICE_STATE);
        Reads = EchoReads;
        CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, Buffers) == STATUS_INVALID_DEVICE_STATE);
        CHECK(EchoReads == Reads && EchoWrites == 1 && RingTail[0] == 0x3DBD);
        StopEchoModel(Buffers);
    }

    SetEchoModel(Buffers, EchoBlocked);
    CHECK(Ps4UvdProbeLiverpoolBlockedRing(0x1002, Signature, Buffers) == STATUS_IO_TIMEOUT);
    CHECK(EchoWrites == 1 && StallUs == 10000 && UvdMmio[0x3DA4] == 960 && UvdMmio[0x3DA5] == 0);
    CHECK(Buffers->DmaState == Ps4UvdDmaDrainRequired);
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(Buffers) == STATUS_INVALID_DEVICE_STATE);
    StopEchoModel(Buffers);

    SetEchoModel(Buffers, EchoRptrOnly);
    CHECK(Ps4UvdProbeLiverpoolBlockedRing(0x1002, Signature, Buffers) == STATUS_IO_DEVICE_ERROR);
    CHECK(Buffers->DmaState == Ps4UvdDmaDrainRequired);
    StopEchoModel(Buffers);
}

static void
CheckHardwareAliasEcho(PS4_UVD_BOOT_BUFFERS *Buffers)
{
    static const struct
    {
        ULONG VmId, Token;
        ECHO_MODE Mode;
        NTSTATUS Status;
    } Cases[] =
    {
        {0, 0x7E5591, EchoComplete, STATUS_SUCCESS},
        {1, 0x7E5593, EchoComplete, STATUS_SUCCESS},
        {1, 0x7E5591, EchoComplete, STATUS_IO_DEVICE_ERROR},
        {1, 0, EchoRptrOnly, STATUS_IO_TIMEOUT},
        {1, 0, EchoIgnoreWrite, STATUS_IO_DEVICE_ERROR}
    };

    AliasEchoAddress = UINT64_C(0xF00181000);
    for (size_t Index = 0; Index < RTL_NUMBER_OF(Cases); ++Index)
    {
        SetEchoModel(Buffers, Cases[Index].Mode);
        UvdMmio[0x3DA4] = UvdMmio[0x3DA5] = 0;
        AliasEchoActive = TRUE;
        AliasEchoVmId = Cases[Index].VmId;
        EchoToken = Cases[Index].Token;
        CHECK(Ps4UvdRunLiverpoolAliasEcho(0x1002, 0x00710FC0, Buffers, AliasEchoAddress, AliasEchoVmId) ==
              Cases[Index].Status);
        CHECK(EchoWrites == (EchoMode == EchoIgnoreWrite ? 6 : 7));
        if (EchoMode == EchoRptrOnly)
            CHECK(UvdMmio[0x3DA4] == 64 && UvdMmio[0x3DBD] == 0xCAFEDEAD);
        CHECK(Ps4UvdReleaseLiverpoolBootBuffers(Buffers) == STATUS_INVALID_DEVICE_STATE);
        AliasEchoActive = FALSE;
        StopEchoModel(Buffers);
    }
}

static void
CheckHardwareStart(PS4_UVD_BOOT_BUFFERS *Owner)
{
    StartingOwner = Owner;
    BootGmc.MmioBase = (volatile UCHAR *)UvdMmio;
    BootGmc.MmioLength = sizeof(UvdMmio);
    memset(UvdMmio, 0, sizeof(UvdMmio));
    UvdMmio[0x394] = 0x80000;
    CHECK(Ps4UvdStartLiverpool(0x1002, 0x00710FC0, 0x12011003, Owner) == STATUS_DEVICE_BUSY);
    CHECK(Owner->DmaState == Ps4UvdDmaUnarmed && StartWrites == 0);

    UvdMmio[0x394] = 0;
    StartDropRegister = 0x3DA0;
    CHECK(Ps4UvdStartLiverpool(0x1002, 0x00710FC0, 0x12011003, Owner) == STATUS_IO_DEVICE_ERROR);
    CHECK(Owner->DmaState == Ps4UvdDmaDrainRequired && StartDelays == 0);
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(Owner) == STATUS_INVALID_DEVICE_STATE);

    for (ULONG Ready = 0; Ready < 2; ++Ready)
    {
        memset(UvdMmio, 0, sizeof(UvdMmio));
        DmaBarrier = HdpFlushed = FALSE;
        Owner->DmaState = Ps4UvdDmaUnarmed;
        StartDelays = 0;
        StartDropRegister = 0;
        StartReportReady = Ready != 0;
        CHECK(Ps4UvdStartLiverpool(0x1002, 0x00710FC0, 0x12011003, Owner) ==
              (Ready ? STATUS_SUCCESS : STATUS_IO_TIMEOUT));
        CHECK(Owner->DmaState == (Ready ? Ps4UvdDmaArmed : Ps4UvdDmaDrainRequired));
        CHECK((Owner->BootEpoch != 0) == (Ready != 0));
        CHECK(UvdMmio[0x3DA9] == (Ready ? 0x0100010C : 0x0101010C));
        CHECK(StartDelays == (Ready ? 4 : 67));
    }
    StartingOwner = NULL;
    Owner->DmaState = Ps4UvdDmaUnarmed;
    BootGmc.MmioBase = NULL;
    BootGmc.MmioLength = 0;
}

static void
CheckVramDecode(PS4_UVD_BOOT_BUFFERS *Owner, ULONG Signature, PS4_UVD_H264_WORKSPACE *Workspace)
{
    static const UCHAR Expected[] = {
        0, 1, 2, 3, 10, 11, 12, 13, 20, 21, 22, 23, 30, 31, 32, 33,
        60, 160, 61, 161, 62, 162, 63, 163
    };
    enum { LumaPitch = 8, ChromaPitch = 12, ChromaOffset = 36 };
    UCHAR Output[ChromaOffset + ChromaPitch + 5];
    PS4_UVD_NV12_READBACK Readback = {
        .Destination = Output, .DestinationBytes = sizeof(Output), .Width = 4, .Height = 3,
        .LumaPitch = LumaPitch, .ChromaPitch = ChromaPitch, .ChromaOffset = ChromaOffset
    };
    PS4_UVD_H264_PICTURE Picture;
    PS4_UVD_H264_DECODE Scratch;
    PS4_UVD_SESSION_COMMAND Command;
    PS4_UVD_H264_LIVE_SESSION *Session = &Workspace->Session;
    PS4_GPU_ALLOC *Upload = &Workspace->Upload;
    const PS4_GPU_ALLOC *Target = &Workspace->Target;
    const UCHAR *Slice = Ps4UvdBuildTestMainPicture(0, TRUE, &Picture);

    for (FailWorkspaceAllocation = 1; FailWorkspaceAllocation <= 3; ++FailWorkspaceAllocation)
    {
        CHECK(Ps4UvdPrepareLiverpoolH264Workspace(Owner, 1, 320, 192, Picture.BitstreamBytes, Workspace) ==
              STATUS_INSUFFICIENT_RESOURCES);
        CHECK(WorkspaceAllocs == 0 && Workspace->Owner == NULL && Owner->Workspace == NULL);
    }
    FailWorkspaceAllocation = 0;
    DecodeDpb[0] = 0xA5;
    for (InvalidWorkspaceMapping = 1; InvalidWorkspaceMapping <= 3; ++InvalidWorkspaceMapping)
    {
        CHECK(Ps4UvdPrepareLiverpoolH264Workspace(Owner, 1, 320, 192, Picture.BitstreamBytes, Workspace) ==
              STATUS_INVALID_ADDRESS);
        CHECK(WorkspaceAllocs == 0 && Workspace->Owner == NULL && Owner->Workspace == NULL && DecodeDpb[0] == 0xA5);
    }
    InvalidWorkspaceMapping = 0;
    CHECK(Ps4UvdPrepareLiverpoolH264Workspace(Owner, 1, 320, 192, Picture.BitstreamBytes, Workspace) == STATUS_SUCCESS);
    PS4_UVD_H264_WORKSPACE Duplicate = {0};
    CHECK(Ps4UvdPrepareLiverpoolH264Workspace(Owner, 2, 320, 192, Picture.BitstreamBytes, &Duplicate) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(Ps4UvdReleaseLiverpoolH264Workspace(Owner, Workspace) == STATUS_INVALID_DEVICE_STATE);
    CHECK(WorkspaceAllocs == 3);

    BeginEchoModel(Owner, EchoComplete);
    const PS4_GPU_ALLOC UploadCopy = *Upload;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         Session, &UploadCopy, 1, &Command) == STATUS_INVALID_DEVICE_STATE);
    ++Upload->CpuPhys;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         Session, Upload, 1, &Command) == STATUS_INVALID_ADDRESS);
    CHECK(EchoWrites == 0);
    --Upload->CpuPhys;
    DecodeHeader = &DecodeUpload.Header;
    DecodeDelays = 0;
    CHECK(Ps4UvdCommandLiverpoolH264Workspace(0x1002, Signature, Owner, Ps4UvdSessionCreate, &Command) ==
          STATUS_SUCCESS && EchoToken == 1);
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    UCHAR BadPrefix[80];
    CHECK(Picture.BitstreamBytes <= sizeof(BadPrefix));
    memcpy(BadPrefix, Slice, Picture.BitstreamBytes);
    BadPrefix[0] = 1;
    CHECK(Ps4UvdDecodeLiverpoolH264Workspace(0x1002, Signature, Owner, &Picture, BadPrefix,
                                           Picture.BitstreamBytes, NULL, &Scratch) ==
          STATUS_INVALID_PARAMETER && EchoWrites == 0 && Owner->DmaState == Ps4UvdDmaArmed);
    CHECK(Ps4UvdDecodeLiverpoolH264Workspace(0x1002, Signature, Owner, &Picture, Slice,
                                           Picture.BitstreamBytes + 1, NULL, &Scratch) ==
          STATUS_BUFFER_TOO_SMALL && EchoWrites == 0);
    memset(DecodeTarget, 0xA5, sizeof(DecodeTarget));
    memset(Output, 0xA5, sizeof(Output));
    for (ULONG Row = 0; Row < 4; ++Row)
        memcpy((UCHAR *)DecodeTarget + Row * 512, Expected + Row * 4, 4);
    for (ULONG Row = 0; Row < 2; ++Row)
        memcpy((UCHAR *)DecodeTarget + 98304 + Row * 512, Expected + 16 + Row * 4, 4);

    Nv12ReadbackActive = TRUE;
    Nv12ReadbackFlushes = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, Session, &Picture, Slice,
                                         Picture.BitstreamBytes, Upload, Target, 1, 2, &Readback, &Scratch) ==
          STATUS_INVALID_PARAMETER);
    Readback.Height = 4;
    Readback.ChromaOffset = LumaPitch * 3;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, Session, &Picture, Slice,
                                         Picture.BitstreamBytes, Upload, Target, 1, 2, &Readback, &Scratch) ==
          STATUS_INVALID_PARAMETER);
    Readback.ChromaOffset = ChromaOffset;
    Readback.DestinationBytes = sizeof(Output) - 2;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, Session, &Picture, Slice,
                                         Picture.BitstreamBytes, Upload, Target, 1, 2, &Readback, &Scratch) ==
          STATUS_BUFFER_TOO_SMALL);
    CHECK(EchoWrites == 0 && Nv12ReadbackFlushes == 0);
    for (ULONG Byte = 0; Byte < sizeof(Output); ++Byte)
        CHECK(Output[Byte] == 0xA5);
    Readback.DestinationBytes = sizeof(Output);
    DXVA_PicParams_H264 Params = {
        .wFrameWidthInMbsMinus1 = 19, .wFrameHeightInMbsMinus1 = 11,
        .num_ref_frames = 4, .chroma_format_idc = 1, .frame_mbs_only_flag = 1, .MbsConsecutiveFlag = 1,
        .RefPicFlag = 1, .IntraPicFlag = 1, .weighted_pred_flag = 1, .weighted_bipred_idc = 2,
        .entropy_coding_mode_flag = 1, .deblocking_filter_control_present_flag = 1,
        .direct_8x8_inference_flag = 1, .pic_init_qp_minus26 = -10,
        .chroma_qp_index_offset = -2, .second_chroma_qp_index_offset = -2,
        .log2_max_pic_order_cnt_lsb_minus4 = 2
    };
    DXVA_Qmatrix_H264 Matrices;
    DXVA_Slice_H264_Short Control = {.SliceBytesInBuffer = Picture.BitstreamBytes};
    UCHAR Saved[sizeof(Sps) + 8];
    UCHAR SequenceHeader[sizeof(Saved)] = {0, 0, 1};
    PS4_UVD_DXVA_SEQUENCE Sequence = {.Data = Saved, .Capacity = sizeof(Saved)};
    const UCHAR Pps[] = {0, 0, 1, 0x68, 0xe0};
    memset(Params.RefFrameList, 0xff, sizeof(Params.RefFrameList));
    memset(&Matrices, 16, sizeof(Matrices));
    memcpy(SequenceHeader + 3, Sps, sizeof(Sps));
    memcpy(SequenceHeader + 3 + sizeof(Sps), Pps, sizeof(Pps));
    DXVADDI_DECODEBUFFERDESC Descs[] = {
        {.hBuffer = &Params, .CompressedBufferType = D3DDDIFMT_PICTUREPARAMSDATA, .DataSize = sizeof(Params)},
        {.hBuffer = &Matrices, .CompressedBufferType = D3DDDIFMT_INVERSEQUANTIZATIONDATA, .DataSize = sizeof(Matrices)},
        {.hBuffer = &Control, .CompressedBufferType = D3DDDIFMT_SLICECONTROLDATA, .DataSize = sizeof(Control)},
        {.hBuffer = &Picture, .CompressedBufferType = D3DDDIFMT_BITSTREAMDATA, .DataSize = Picture.BitstreamBytes}
    };
    const PS4_UVD_DXVA_MAPPING Maps[] = {
        {(const UCHAR *)&Params, sizeof(Params), D3DDDIFMT_PICTUREPARAMSDATA},
        {(const UCHAR *)&Matrices, sizeof(Matrices), D3DDDIFMT_INVERSEQUANTIZATIONDATA},
        {(const UCHAR *)&Control, sizeof(Control), D3DDDIFMT_SLICECONTROLDATA},
        {Slice, Picture.BitstreamBytes, D3DDDIFMT_BITSTREAMDATA}
    };
    const D3DDDIARG_DECODEEXECUTE Execute = {
        .hDecode = Session, .NumCompBuffers = RTL_NUMBER_OF(Descs), .pCompressedBuffers = Descs
    };
    PS4_UVD_H264_PICTURE Translated;
    const UCHAR *Vcl = NULL;
    CHECK(Ps4UvdPrepareDxvaH264Execute(&Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps),
          SequenceHeader, sizeof(SequenceHeader), &Translated, &Vcl) == STATUS_SUCCESS);
    PS4_UVD_H264_FRAME_TRANSFER Transfer = {
        .Session = 1, .BitstreamBo = 2, .Nv12Bo = 3, .VisibleWidth = 320, .VisibleHeight = 180,
        .Picture = Translated
    };
    CHECK(Ps4UvdValidFrameTransfer(&Transfer) &&
          Ps4UvdGetPackedNv12Bytes(Transfer.VisibleWidth, Transfer.VisibleHeight) == 86400);
    Transfer.Nv12Bo = Transfer.BitstreamBo;
    CHECK(!Ps4UvdValidFrameTransfer(&Transfer));
    Transfer.Nv12Bo = 3;
    Transfer.VisibleHeight = 194;
    CHECK(!Ps4UvdValidFrameTransfer(&Transfer));
    Transfer.VisibleHeight = 180;
    Transfer.Picture.BitstreamBytes = PS4_UVD_H264_MAX_TRANSFER_BYTES;
    CHECK(Ps4UvdValidFrameTransfer(&Transfer));
    ++Transfer.Picture.BitstreamBytes;
    CHECK(!Ps4UvdValidFrameTransfer(&Transfer));
    Transfer.Picture = Translated;
    CHECK(Ps4UvdDecodeLiverpoolH264Workspace(0x1002, Signature, Owner, &Translated, Vcl,
                                           Translated.BitstreamBytes, &Readback, &Scratch) == STATUS_SUCCESS);
    CHECK(EchoToken == 2 && DecodeHeader->Feedback[1] == 1);
    CHECK(Nv12ReadbackFlushes == 1);
    for (ULONG Byte = 0; Byte < sizeof(Output); ++Byte)
    {
        const ULONG PlaneOffset = Byte < ChromaOffset ? Byte : Byte - ChromaOffset;
        const ULONG Pitch = Byte < ChromaOffset ? LumaPitch : ChromaPitch;
        const ULONG Row = PlaneOffset / Pitch, X = PlaneOffset % Pitch;
        const UCHAR Value = X >= 4 || Row >= (Byte < ChromaOffset ? 4 : 2) ? 0xA5 :
                            Expected[(Byte < ChromaOffset ? 0 : 16) + Row * 4 + X];
        CHECK(Output[Byte] == Value);
    }
    UCHAR Surface[44], SurfaceExpected[sizeof(Surface)];
    const PS4_UVD_NV12_MEMORY SourceLayout = {sizeof(Output), ChromaOffset, LumaPitch, ChromaPitch};
    PS4_UVD_NV12_MEMORY SurfaceLayout = {sizeof(Surface) - 1, 30, 6, 10};
    memset(Surface, 0xCC, sizeof(Surface));
    memset(SurfaceExpected, 0xCC, sizeof(SurfaceExpected));
    CHECK(Ps4UvdCopyDxvaNv12(Surface, &SurfaceLayout, Output, &SourceLayout, 4, 4) ==
          STATUS_INVALID_PARAMETER && memcmp(Surface, SurfaceExpected, sizeof(Surface)) == 0);
    SurfaceLayout.Bytes = sizeof(Surface);
    CHECK(Ps4UvdCopyDxvaNv12(Surface, &SurfaceLayout, Output, &SourceLayout, 4, 4) == STATUS_SUCCESS);
    for (ULONG Row = 0; Row < 4; ++Row)
        memcpy(SurfaceExpected + Row * 6, Expected + Row * 4, 4);
    for (ULONG Row = 0; Row < 2; ++Row)
        memcpy(SurfaceExpected + 30 + Row * 10, Expected + 16 + Row * 4, 4);
    CHECK(memcmp(Surface, SurfaceExpected, sizeof(Surface)) == 0);
    Nv12ReadbackActive = FALSE;
    UCHAR Packed[sizeof(Expected) + 1];
    memset(Packed, 0xCC, sizeof(Packed));
    Transfer.VisibleWidth = Transfer.VisibleHeight = 4;
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    ++Transfer.Session;
    CHECK(Ps4UvdDecodeLiverpoolH264Packed(0x1002, Signature, Owner, &Transfer, Vcl,
          Translated.BitstreamBytes, Packed, sizeof(Packed), &Scratch) == STATUS_INVALID_DEVICE_STATE);
    --Transfer.Session;
    CHECK(Ps4UvdDecodeLiverpoolH264Packed(0x1002, Signature, Owner, &Transfer, Vcl,
          Translated.BitstreamBytes, Packed, sizeof(Expected) - 1, &Scratch) == STATUS_BUFFER_TOO_SMALL);
    CHECK(EchoWrites == 0 && Packed[0] == 0xCC);
    Nv12ReadbackActive = TRUE;
    McTrafficReads = 0;
    Owner->ProbeMcTraffic = TRUE;
    CHECK(Ps4UvdDecodeLiverpoolH264Packed(0x1002, Signature, Owner, &Transfer, Vcl,
          Translated.BitstreamBytes, Packed, sizeof(Packed), &Scratch) == STATUS_SUCCESS);
    Owner->ProbeMcTraffic = FALSE;
    Nv12ReadbackActive = FALSE;
    CHECK(McTrafficReads == 1 && EchoToken == 3 && memcmp(Packed, Expected, sizeof(Expected)) == 0 &&
          Packed[sizeof(Expected)] == 0xCC);
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    CHECK(Ps4UvdCommandLiverpoolH264Workspace(0x1002, Signature, Owner, Ps4UvdSessionDestroy, &Command) ==
          STATUS_SUCCESS && EchoToken == 4);
    memset(DecodeDpb, 0xA5, sizeof(DecodeDpb));
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    CHECK(Ps4UvdCommandLiverpoolH264Workspace(0x1002, Signature, Owner, Ps4UvdSessionCreate, &Command) ==
          STATUS_SUCCESS && EchoToken == 5);
    for (ULONG Index = 0; Index < Workspace->Dpb.Size / sizeof(ULONG); ++Index)
        CHECK(DecodeDpb[Index] == 0);
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    CHECK(Ps4UvdCommandLiverpoolH264Workspace(0x1002, Signature, Owner, Ps4UvdSessionDestroy, &Command) ==
          STATUS_SUCCESS && EchoToken == 6);
    Workspace->LastFence = UINT32_MAX;
    BeginEchoModel(Owner, EchoComplete);
    CHECK(Ps4UvdCommandLiverpoolH264Workspace(0x1002, Signature, Owner, Ps4UvdSessionCreate, &Command) ==
          STATUS_INVALID_DEVICE_STATE && EchoWrites == 0);
    DecodeHeader = NULL;
}

static void
CheckHardwareRestart(void)
{
    const ULONG Signature = 0x00710FC0, Geometry = 0x12011003, SavedIndex = 0xE60;
    ULONGLONG PreviousEpoch = 0;
    PS4_UVD_BOOT_BUFFERS Owner = {0};
    PS4_UVD_H264_WORKSPACE Workspace = {0};

    memset(UvdMmio, 0, sizeof(UvdMmio));
    BootGmc.MmioBase = (volatile UCHAR *)UvdMmio;
    BootGmc.MmioLength = sizeof(UvdMmio);
    StopPortIndex = SavedIndex;
    IgnoredStopPortIndex = 0;

    for (ULONG Cycle = 0; Cycle < 5; ++Cycle)
    {
        DmaBarrier = HdpFlushed = FALSE;
        const BOOLEAN VramRing = Cycle != 0;
        CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, VramRing, &Owner) == STATUS_SUCCESS);
        const ULONG RingPage = Owner.Ring.GartStartPage;
        CHECK((BootGartPtes[RingPage] != 0) == !VramRing);
        if (VramRing)
        {
            PS4_UVD_BOOT_REGISTER_IMAGE Image;

            ++Owner.Ring.CpuPhys;
            CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(&Owner, Geometry, &Image) == STATUS_INVALID_ADDRESS);
            --Owner.Ring.CpuPhys;
        }

        DmaBarrier = HdpFlushed = FALSE;
        StartingOwner = &Owner;
        StartDropRegister = StartDelays = 0;
        StartReportReady = TRUE;
        CHECK(Ps4UvdStartLiverpool(0x1002, Signature, Geometry, &Owner) == STATUS_SUCCESS);
        CHECK(Owner.BootEpoch > PreviousEpoch && Owner.ActiveSession == NULL);
        PreviousEpoch = Owner.BootEpoch;
        StartingOwner = NULL;

        BeginEchoModel(&Owner, EchoComplete);
        CHECK(Ps4UvdRunLiverpoolRingEcho(0x1002, Signature, &Owner) == STATUS_SUCCESS);
        CHECK(UvdMmio[0x3DA4] == 64 && UvdMmio[0x3DA5] == 64);
        if (VramRing)
            CheckVramDecode(&Owner, Signature, &Workspace);
        CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Owner) == STATUS_INVALID_DEVICE_STATE);
        CHECK(VcpuAllocated && RingAllocated && (BootGartPtes[RingPage] != 0) == !VramRing);

        EchoMode = EchoOff;
        CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, 0, 0, NULL, 0, &Owner) ==
              STATUS_INVALID_PARAMETER);
        CHECK(VcpuAllocated && RingAllocated && Owner.DmaState == Ps4UvdDmaArmed);
        if (VramRing)
            CHECK(WorkspaceAllocs == 3 && Owner.Workspace == &Workspace && Workspace.Owner == &Owner);
        BeginStopModel(0x240, 0x3F);
        if (Cycle == 2)
        {
            PreHubStatus = 0x400;
            CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8, NULL, 0,
                                               &Owner) == STATUS_IO_TIMEOUT);
            CHECK(Owner.DmaState == Ps4UvdDmaStopUnproven && StopWrites == 4 && PostHubReads == 0);
            CHECK(VcpuAllocated && RingAllocated && WorkspaceAllocs == 3 && Owner.Workspace == &Workspace);
            PreHubStatus = 0;
            CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8, NULL, 0,
                                               &Owner) == STATUS_INVALID_DEVICE_STATE);
            CHECK(VcpuAllocated && RingAllocated && WorkspaceAllocs == 3 && StopWrites == 4);
            /* Only the fake device has an unconditional reset for fixture cleanup. */
            UvdMmio[0x3DAF] = 0;
            Owner.DmaState = Ps4UvdDmaStopped;
        }
        if (Cycle >= 3)
        {
            const BOOLEAN LostMmio = Cycle == 3;
            const PS4_GPU_ALLOC Dpb = Workspace.Dpb, Target = Workspace.Target, Upload = Workspace.Upload;
            PostHubStatus = LostMmio ? UINT32_MAX : 0x800;
            CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8,
                                               (volatile UCHAR *)UvdMmio, sizeof(UvdMmio), &Owner) ==
                  (LostMmio ? STATUS_DEVICE_NOT_READY : STATUS_IO_TIMEOUT));
            const ULONG FailedReads = PostHubReads;
            CHECK(Owner.DmaState == Ps4UvdDmaStopUnproven &&
                  (LostMmio ? FailedReads == 1 : FailedReads > 1) && StopWrites == 6);
            CHECK(VcpuAllocated && RingAllocated && WorkspaceAllocs == 3 && Owner.Workspace == &Workspace);
            PostHubStatus = 0;
            CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, 0, 0,
                                               (volatile UCHAR *)UvdMmio, sizeof(UvdMmio), &Owner) ==
                  STATUS_INVALID_DEVICE_STATE);
            CHECK(VcpuAllocated && RingAllocated && WorkspaceAllocs == 3 && StopWrites == 6 &&
                  PostHubReads == FailedReads && Workspace.Dpb.CpuVa == Dpb.CpuVa &&
                  Workspace.Target.CpuVa == Target.CpuVa && Workspace.Upload.CpuVa == Upload.CpuVa);
            Owner.DmaState = Ps4UvdDmaStopped; /* Fixture cleanup only. */
        }
        CHECK(Ps4UvdStopAndReleaseLiverpool(0x1002, 0x9923, Signature, TEST_UVD_IO_BASE, 8, NULL, 0,
                                           &Owner) == STATUS_SUCCESS);
        CHECK(PreDrainReads == 2 && PostDrainReads == (Cycle == 2 ? 0 : 2) &&
              !StopPortLocked && StopPortIndex == SavedIndex);
        StopTestActive = FALSE;
        CHECK(WorkspaceAllocs == 0 && Owner.Workspace == NULL && Workspace.Owner == NULL);
        CHECK(!VcpuAllocated && !RingAllocated && BootGartPtes[RingPage] == 0 && Owner.BootEpoch == 0);
    }
    EchoOwner = NULL;
    BootGmc.MmioBase = NULL;
    BootGmc.MmioLength = 0;
}

static void
CheckHardwareDecodeSubmission(PS4_UVD_BOOT_BUFFERS *Owner)
{
    static const struct
    {
        ECHO_MODE Mode;
        NTSTATUS Status;
        ULONG Delays;
    } Cases[] =
    {
        {EchoComplete, STATUS_SUCCESS, 1},
        {EchoRptrOnly, STATUS_IO_TIMEOUT, 64},
        {EchoContextOnly, STATUS_IO_TIMEOUT, 64},
        {EchoIgnoreWrite, STATUS_IO_DEVICE_ERROR, 0},
        {EchoLostMmio, STATUS_IO_DEVICE_ERROR, 1},
        {EchoWrongFence, STATUS_IO_DEVICE_ERROR, 1},
        {EchoNoFeedback, STATUS_IO_DEVICE_ERROR, 1},
        {EchoWrongFeedback, STATUS_IO_DEVICE_ERROR, 1},
        {EchoFailedFeedback, STATUS_IO_DEVICE_ERROR, 1}
    };
    const UCHAR Slice[] = {0, 0, 1, 0x65, 0xB8, 0x60};
    const PS4_UVD_H264_PICTURE Picture = {
        .CodedWidth = 320, .CodedHeight = 192, .BitstreamBytes = sizeof(Slice),
        .ProfileIdc = 66, .LevelIdc = 13, .PocType = 2, .PpsFlags = 8
    };
    static ULONG TargetMapping[147456 / sizeof(ULONG)];
    PS4_GPU_ALLOC Dpb = {
        .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .CpuVaMapped = TRUE, .CpuVa = DecodeDpb,
        .GpuMcAddr = BootGmc.McFbBase + 0x10000000, .CpuPhys = BootGmc.VramPhysBase + 0x10000000,
        .Size = sizeof(DecodeDpb), .PageCount = sizeof(DecodeDpb) / PAGE_SIZE
    };
    PS4_GPU_ALLOC Target = {
        .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .CpuVaMapped = TRUE, .CpuVa = &TargetMapping,
        .GpuMcAddr = BootGmc.McFbBase + 0x20000000, .CpuPhys = BootGmc.VramPhysBase + 0x20000000,
        .Size = 147456, .PageCount = 147456 / PAGE_SIZE
    };
    PS4_UVD_H264_LIVE_SESSION Session = {
        .Description = {
            .Handle = 3, .CodedWidth = 320, .CodedHeight = 192,
            .Dpb = {Dpb.GpuMcAddr, Dpb.Size}
        },
        .DpbAllocation = &Dpb
    };
    static ULONG OtherDpbMapping[2359296 / sizeof(ULONG)];
    PS4_GPU_ALLOC OtherDpb = Dpb;
    PS4_UVD_H264_LIVE_SESSION Other = Session;
    const ULONG Signature = 0x00710FC0;
    const PS4_GPU_ALLOC Upload = {
        .Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .CpuVaMapped = TRUE, .CpuVa = &DecodeUpload,
        .GpuMcAddr = BootGmc.GartMcBase + 2 * PAGE_SIZE, .Size = sizeof(DecodeUpload),
        .GartStartPage = 2, .PageCount = 3
    };
    PS4_UVD_H264_DECODE Scratch;
    PS4_UVD_SESSION_COMMAND SessionScratch;

    for (ULONG Page = 0; Page < Upload.PageCount; ++Page)
        BootGartPtes[Upload.GartStartPage + Page] = (0x33400000 + 2 * Page * PAGE_SIZE) | 0x67;
    SetEchoModel(Owner, EchoComplete);
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(EchoWrites == 0);
    Dpb.Size -= PAGE_SIZE;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_INVALID_ADDRESS);
    CHECK(EchoWrites == 0 && Session.State == Ps4UvdH264SessionClosed);
    Dpb.Size += PAGE_SIZE;
    DecodeHeader = &DecodeUpload.Header;
    DecodeDelays = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_SUCCESS);
    CHECK(Session.State == Ps4UvdH264SessionOpen && Session.Owner == Owner);
    PS4_UVD_H264_LIVE_SESSION Copy = Session;
    PS4_UVD_H264_LIVE_SESSION Duplicate = {.Description = Session.Description, .DpbAllocation = &Dpb};
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Duplicate, &Upload, 2, &SessionScratch) == STATUS_INVALID_DEVICE_STATE);
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Copy, &Picture,
                                         Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(DecodeHeader->Message[1] == 0 && DecodeHeader->Message[2] == 3 && DecodeHeader->Fence == 2);
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_INVALID_DEVICE_STATE);
    Session.Description.Handle++;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionDestroy,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_INVALID_DEVICE_STATE);
    Session.Description.Handle--;
    const PS4_GPU_ALLOC CopiedDpb = Dpb;
    Session.DpbAllocation = &CopiedDpb;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                         Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_DEVICE_STATE);
    Session.DpbAllocation = &Dpb;
    CHECK(EchoWrites == 1);
    OtherDpb.CpuVa = OtherDpbMapping;
    OtherDpb.GpuMcAddr = BootGmc.McFbBase + 0x30000000;
    OtherDpb.CpuPhys = BootGmc.VramPhysBase + 0x30000000;
    Other.Description.Handle++;
    Other.DpbAllocation = &OtherDpb;
    Other.Description.Dpb.McAddress = OtherDpb.GpuMcAddr;
    Other.Description.Dpb.Bytes = OtherDpb.Size;
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Other, &Upload, 3, &SessionScratch) == STATUS_SUCCESS);
    CHECK(Owner->OpenSessionCount == 2);
    BeginEchoModel(Owner, EchoComplete);
    DecodeDelays = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionDestroy,
                                         &Other, &Upload, 4, &SessionScratch) == STATUS_SUCCESS);
    CHECK(Owner->OpenSessionCount == 1);
    DecodeHeader = NULL;
    StopEchoModel(Owner);
    SetEchoModel(Owner, EchoComplete);
    const ULONGLONG Epoch = Owner->BootEpoch;
    ++Owner->BootEpoch;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionDestroy,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_INVALID_DEVICE_STATE);
    CHECK(EchoWrites == 0);
    Owner->BootEpoch = Epoch;
    const ULONGLONG TargetMc = Target.GpuMcAddr, TargetPhys = Target.CpuPhys;
    Target.CpuPhys += PAGE_SIZE;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_ADDRESS);
    Target.GpuMcAddr = BootGmc.McFbBase + BootGmc.McFbSize;
    Target.CpuPhys = BootGmc.VramPhysBase + BootGmc.McFbSize;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_ADDRESS);
    Target.GpuMcAddr = Dpb.GpuMcAddr + Dpb.Size - PAGE_SIZE;
    Target.CpuPhys = Dpb.CpuPhys + Dpb.Size - PAGE_SIZE;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_ADDRESS);
    CHECK(EchoWrites == 0 && Owner->DmaState == Ps4UvdDmaArmed);
    Target.GpuMcAddr = TargetMc;
    Target.CpuPhys = TargetPhys;
    BootGartPtes[Upload.GartStartPage + 2] ^= PAGE_SIZE;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_IO_DEVICE_ERROR);
    CHECK(EchoWrites == 0 && Owner->DmaState == Ps4UvdDmaArmed);
    BootGartPtes[Upload.GartStartPage + 2] ^= PAGE_SIZE;
    UvdMmio[0x3DA1] = 1;
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                        Slice, sizeof(Slice), &Upload, &Target, 1, 2, NULL, &Scratch) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(EchoWrites == 0 && Owner->DmaState == Ps4UvdDmaArmed);

    UvdMmio[0x3DA1] = 0;
    const UCHAR PredictiveSlice[] = {0, 0, 1, 0x41, 0xe3};
    PS4_UVD_H264_PICTURE Predictive = Picture;
    Predictive.BitstreamBytes = sizeof(PredictiveSlice);
    Predictive.FrameNum = 1;
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&Predictive, PredictiveSlice, sizeof(PredictiveSlice)) ==
          STATUS_SUCCESS);
    CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Predictive,
                                        PredictiveSlice, sizeof(PredictiveSlice), &Upload, &Target, 1, 2,
                                        NULL, &Scratch) == STATUS_INVALID_PARAMETER && EchoWrites == 0);

    for (size_t Index = 0; Index < RTL_NUMBER_OF(Cases); ++Index)
    {
        UCHAR Output[6] = {0};
        const PS4_UVD_NV12_READBACK Readback = {
            .Destination = Output, .DestinationBytes = sizeof(Output), .Width = 2, .Height = 2,
            .LumaPitch = 2, .ChromaPitch = 2, .ChromaOffset = 4
        };
        SetEchoModel(Owner, Cases[Index].Mode);
        DecodeHeader = &DecodeUpload.Header;
        DecodeHeader->Fence = 2;
        DecodeDelays = 0;
        Nv12ReadbackActive = Cases[Index].Mode == EchoFailedFeedback;
        Nv12ReadbackFlushes = 0;
        CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Picture,
                                            Slice, sizeof(Slice), &Upload, &Target, 1, 2,
                                            Nv12ReadbackActive ? &Readback : NULL, &Scratch) ==
              Cases[Index].Status);
        CHECK(Nv12ReadbackFlushes == 0);
        Nv12ReadbackActive = FALSE;
        CHECK(EchoWrites == 1 && HdpFlushed && DecodeDelays == Cases[Index].Delays);
        CHECK(Owner->DmaState == (Cases[Index].Status == STATUS_SUCCESS ?
                                 Ps4UvdDmaArmed : Ps4UvdDmaDrainRequired));
        if (Cases[Index].Status == STATUS_SUCCESS)
        {
            CHECK(UvdMmio[0x3DA4] == 0 && UvdMmio[0x3DA5] == 0 && DecodeHeader->Fence == 2);
            BeginEchoModel(Owner, EchoComplete);
            DecodeDelays = 0;
            CHECK(Ps4UvdSubmitLiverpoolH264Decode(0x1002, Signature, Owner, &Session, &Predictive,
                                                PredictiveSlice, sizeof(PredictiveSlice), &Upload, &Target,
                                                2, 3, NULL, &Scratch) == STATUS_SUCCESS);
        }
        else
            CHECK(Ps4UvdReleaseLiverpoolBootBuffers(Owner) == STATUS_INVALID_DEVICE_STATE);
        DecodeHeader = NULL;
        StopEchoModel(Owner);
    }

    SetEchoModel(Owner, EchoComplete);
    DecodeHeader = &DecodeUpload.Header;
    DecodeDelays = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionDestroy,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_SUCCESS);
    CHECK(Session.State == Ps4UvdH264SessionClosed && Session.Owner == NULL);
    CHECK(DecodeHeader->Message[1] == 2 && DecodeHeader->Message[2] == 3 && DecodeHeader->Fence == 2);
    DecodeHeader = NULL;
    StopEchoModel(Owner);

    SetEchoModel(Owner, EchoRptrOnly);
    DecodeHeader = &DecodeUpload.Header;
    DecodeDelays = 0;
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_IO_TIMEOUT);
    CHECK(Session.State == Ps4UvdH264SessionUnproven && Session.Owner == Owner);
    CHECK(Owner->DmaState == Ps4UvdDmaDrainRequired);
    CHECK(Ps4UvdSubmitLiverpoolH264Session(0x1002, Signature, Owner, Ps4UvdSessionCreate,
                                         &Session, &Upload, 2, &SessionScratch) == STATUS_INVALID_DEVICE_STATE);
    CHECK(EchoWrites == 1);
    DecodeHeader = NULL;
    StopEchoModel(Owner);
    for (ULONG Page = 0; Page < Upload.PageCount; ++Page)
        BootGartPtes[Upload.GartStartPage + Page] = 0;
}

static void
CheckMappedRing(PS4_UVD_BOOT_BUFFERS *Buffers)
{
    const ULONG Page = Buffers->Ring.GartStartPage;
    const ULONGLONG Pte = BootGartPtes[Page];

    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_SUCCESS);
    CheckNops(BootRing, 1024);
    CHECK(BootRing[1024] == 0xA5A5A5A5 && BootGartPtes[Page] == Pte);

    Buffers->DmaState = Ps4UvdDmaArmed;
    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_INVALID_DEVICE_STATE);
    Buffers->DmaState = Ps4UvdDmaUnarmed;

    Buffers->Ring.GartStartPage = Page - 1;
    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_INVALID_ADDRESS);
    Buffers->Ring.GartStartPage = Page;
    BootGartPtes[Page] = Pte ^ PAGE_SIZE;
    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_IO_DEVICE_ERROR);
    BootGartPtes[Page] = Pte & ~PS4_GMC7_VM_PTE_SNOOPED;
    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_IO_DEVICE_ERROR);
    BootGartPtes[Page] = Pte;
    CheckNops(BootRing, 1024);

    CorruptEcho = TRUE;
    CHECK(Ps4UvdProbeLiverpoolRing(Buffers) == STATUS_IO_DEVICE_ERROR);
    CorruptEcho = FALSE;
    CheckNops(BootRing, 1024);
    CHECK(BootRing[1024] == 0xA5A5A5A5);
}

static void
CheckBootRegisterImage(PS4_UVD_BOOT_BUFFERS *Buffers)
{
    const PS4_UVD_REGISTER_VALUE Expected[] =
    {
        {0x3BD3, 0x12011003}, {0x3BD4, 0x12011003}, {0x3BD5, 0x12011003},
        {0x3C5F, 0x00200000}, {0x3C5E, 0x0000000F},
        {0x3D82, 0x00000000}, {0x3D83, 0x0007D000},
        {0x3D84, 0x0000FA00}, {0x3D85, 0x00040000},
        {0x3D86, 0x00017A00}, {0x3D87, 0x00120800},
        {0x3DA9, 0x0101010C}, {0x3DA1, 0}, {0x3DA3, 0},
        {0x3C69, 0x4FFFF000}, {0x3C68, 0x0000000F},
        {0x3DA6, 0}, {0x3DA4, 0}, {0x3DA5, 0}
    };
    PS4_UVD_BOOT_REGISTER_IMAGE Image, Saved;
    const ULONG Page = Buffers->Ring.GartStartPage;
    const ULONGLONG Pte = BootGartPtes[Page];
    const ULONGLONG VcpuBase = Buffers->Vcpu.GpuMcAddr;

    CHECK(Buffers->Gmc->MmioBase == NULL);
    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x12011003, &Image) == STATUS_SUCCESS);
    CHECK(sizeof(Image.Entries) == sizeof(Expected));
    for (size_t Index = 0; Index < RTL_NUMBER_OF(Expected); ++Index)
    {
        CHECK(Image.Entries[Index].RegisterDword == Expected[Index].RegisterDword);
        CHECK(Image.Entries[Index].Value == Expected[Index].Value);
    }
    Saved = Image;

    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x10000000, &Image) == STATUS_NOT_SUPPORTED);
    Buffers->DmaState = Ps4UvdDmaArmed;
    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x12011003, &Image) == STATUS_INVALID_DEVICE_STATE);
    Buffers->DmaState = Ps4UvdDmaUnarmed;
    ++Buffers->Vcpu.GpuMcAddr;
    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x12011003, &Image) == STATUS_INVALID_ADDRESS);
    Buffers->Gmc->McFbBase = Buffers->Vcpu.GpuMcAddr = Buffers->Ring.GpuMcAddr;
    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x12011003, &Image) == STATUS_INVALID_ADDRESS);
    Buffers->Gmc->McFbBase = Buffers->Vcpu.GpuMcAddr = VcpuBase;
    BootGartPtes[Page] ^= PAGE_SIZE;
    CHECK(Ps4UvdBuildLiverpoolBootRegisterImage(Buffers, 0x12011003, &Image) == STATUS_IO_DEVICE_ERROR);
    BootGartPtes[Page] = Pte;
    CHECK(memcmp(&Image, &Saved, sizeof(Image)) == 0);
    CheckNops(BootRing, 1024);
}

static void
CheckBootBuffers(void)
{
    const ULONG Signature = 0x00710FC0;
    PS4_UVD_BOOT_BUFFERS Buffers = {0};

    BootGmc = (PS4_GMC7_STATE){
        .PciDeviceId = 0x9923, .Initialized = TRUE, .GartReady = TRUE,
        .VramPhysBase = UINT64_C(0x723000000),
        .McFbBase = UINT64_C(0x0F00200000), .McFbSize = 0x3FE00000,
        .GartMcBase = UINT64_C(0x0F40000000), .GartSize = 0x10000000,
        .GartPtVa = BootGartPtes, .GartPtAlloc = {.Size = sizeof(BootGartPtes)}
    };
    RingMcAddress = BootGmc.GartMcBase;
    memset(Vcpu, 0xA5, sizeof(Vcpu));
    memset(BootRing, 0xA5, sizeof(BootRing));

    FailFirmwareLoad = TRUE;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) ==
          STATUS_OBJECT_NAME_NOT_FOUND);
    FailFirmwareLoad = FALSE;
    Firmware[sizeof(Firmware) - 1] ^= 1;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) == STATUS_CRC_ERROR);
    Firmware[sizeof(Firmware) - 1] ^= 1;
    CHECK(!FirmwareOpen && Buffers.Gmc == NULL && VcpuAllocs == 0 && RingAllocs == 0);

    FailRingAlloc = TRUE;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) ==
          STATUS_INSUFFICIENT_RESOURCES);
    FailRingAlloc = FALSE;
    CHECK(!FirmwareOpen && !VcpuAllocated && !RingAllocated && Buffers.Gmc == NULL);

    RingMcAddress += BootGmc.GartSize;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) == STATUS_INVALID_ADDRESS);
    CHECK(!FirmwareOpen && !VcpuAllocated && !RingAllocated && Buffers.Gmc == NULL);
    CHECK(Vcpu[0] == 0xA5 && BootRing[0] == 0xA5A5A5A5 && !HdpFlushed);

    RingMcAddress -= PAGE_SIZE;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) == STATUS_SUCCESS);
    CHECK(!FirmwareOpen && VcpuAllocated && RingAllocated && HdpFlushed);
    CHECK(Buffers.Gmc == &BootGmc && Buffers.DmaState == Ps4UvdDmaUnarmed);
    CHECK(Buffers.Vcpu.GpuMcAddr == BootGmc.McFbBase && Buffers.Ring.GpuMcAddr == RingMcAddress);
    CheckVcpuImage();
    CheckNops(BootRing, 1024);
    CHECK(BootRing[1024] == 0xA5A5A5A5);
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) ==
          STATUS_INVALID_DEVICE_STATE);
    CHECK(Buffers.Gmc == &BootGmc && VcpuAllocs == 3 && RingAllocs == 2);
    CheckMappedRing(&Buffers);
    CheckBootRegisterImage(&Buffers);

    Buffers.DmaState = Ps4UvdDmaArmed;
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Buffers) == STATUS_INVALID_DEVICE_STATE);
    Buffers.DmaState = Ps4UvdDmaStopUnproven;
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Buffers) == STATUS_INVALID_DEVICE_STATE);
    CHECK(Buffers.Gmc == &BootGmc && VcpuAllocated && RingAllocated);

    SetStopModel(0x240, 0x3F);
    Buffers.DmaState = Ps4UvdDmaArmed;
    CHECK(Quiesce(&Buffers.DmaState) == STATUS_SUCCESS);
    StopTestActive = FALSE;
    FailGttFree = TRUE;
    {
        PS4_UVD_H264_WORKSPACE Workspace = {0};
        Workspace.Owner = &Buffers;
        Workspace.Upload = Buffers.Ring;
        Workspace.Session.DpbAllocation = &Workspace.Dpb;
        Buffers.Workspace = &Workspace;
        Buffers.ActiveSession = &Workspace.Session;
        CHECK(Ps4UvdReleaseLiverpoolH264Workspace(&Buffers, &Workspace) == STATUS_DEVICE_NOT_READY);
        CHECK(Buffers.Workspace == &Workspace && Buffers.ActiveSession == &Workspace.Session &&
              Workspace.Owner == &Buffers && Workspace.Upload.Size != 0 &&
              VcpuAllocated && RingAllocated);
        Buffers.Workspace = NULL;
        Buffers.ActiveSession = NULL;
    }
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Buffers) == STATUS_DEVICE_NOT_READY);
    CHECK(Buffers.Gmc == &BootGmc && Buffers.Ring.Size != 0 &&
          VcpuAllocated && RingAllocated);
    FailGttFree = FALSE;
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Buffers) == STATUS_SUCCESS);
    CHECK(Buffers.Gmc == NULL && Buffers.DmaState == Ps4UvdDmaUnarmed && !VcpuAllocated && !RingAllocated);

    for (ReadbackFault = BadPayload; ReadbackFault <= BadRing; ++ReadbackFault)
    {
        DmaBarrier = HdpFlushed = FALSE;
        CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) ==
              STATUS_IO_DEVICE_ERROR);
        CHECK(HdpFlushed && !FirmwareOpen && !VcpuAllocated && !RingAllocated && Buffers.Gmc == NULL);
    }

    ReadbackFault = ReadbackOk;
    DmaBarrier = HdpFlushed = FALSE;
    CHECK(Ps4UvdPrepareLiverpoolBootBuffers(0x1002, Signature, &BootGmc, FALSE, &Buffers) == STATUS_SUCCESS);
    CheckHardwareStart(&Buffers);
    CheckHardwareEcho(&Buffers);
    CheckHardwareAliasEcho(&Buffers);
    CheckHardwareDecodeSubmission(&Buffers);
    CHECK(Ps4UvdReleaseLiverpoolBootBuffers(&Buffers) == STATUS_SUCCESS);
    CHECK(!FirmwareOpen && !VcpuAllocated && !RingAllocated && Buffers.Gmc == NULL);
    CheckHardwareRestart();
}

static void
CheckRejected(size_t FirmwareBytes, size_t VcpuBytes, NTSTATUS Expected)
{
    memset(Vcpu, 0xA5, sizeof(Vcpu));
    CHECK(Ps4UvdPrepareLiverpoolVcpu(Firmware, FirmwareBytes, Vcpu, VcpuBytes) == Expected);
    for (size_t Byte = 0; Byte < sizeof(Vcpu); ++Byte)
        CHECK(Vcpu[Byte] == 0xA5);
}

static void
WriteDecodeFixture(const PS4_TEST_H264_AU *Au, PS4_UVD_H264_SESSION *Session, ULONG Number)
{
    PS4_UVD_H264_LAYOUT Layout;
    PS4_UVD_H264_DECODE Decode;
    const PS4_UVD_H264_PICTURE *Picture = &Au->Picture;

    CHECK(Ps4UvdGetLiverpoolH264Layout(Picture->CodedWidth, Picture->CodedHeight, Picture->BitstreamBytes,
                                     &Layout) == STATUS_SUCCESS);
    if (Number == 1)
    {
        *Session = (PS4_UVD_H264_SESSION)
        {
            .Handle = 1, .CodedWidth = Picture->CodedWidth, .CodedHeight = Picture->CodedHeight,
            .Dpb = {UINT64_C(0x4334000000), Layout.DpbBytes}
        };
    }
    const SIZE_T UploadBytes = PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET + Layout.PaddedBitstreamBytes;
    UCHAR *Storage = malloc(UploadBytes);
    CHECK(Storage != NULL);
    const PS4_GPU_ALLOC Upload =
    {
        .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .CpuVaMapped = TRUE,
        .CpuVa = Storage, .GpuMcAddr = UINT64_C(0x2112000000), .Size = UploadBytes
    };
    const PS4_UVD_BUFFER_RANGE Target = {UINT64_C(0x8778000000), Layout.TargetBytes};
    CHECK(Ps4UvdStageLiverpoolH264Decode(Session, Picture, Au->SliceAnnexB, Picture->BitstreamBytes,
                                       &Upload, &Target, Number, Number, &Decode) == STATUS_SUCCESS);
    CHECK(fwrite(Storage, 1, sizeof(Decode.Message), stdout) == sizeof(Decode.Message));
    CHECK(fwrite(Storage + PS4_UVD_LIVERPOOL_H264_BITSTREAM_OFFSET, 1,
                 Layout.PaddedBitstreamBytes, stdout) == Layout.PaddedBitstreamBytes);
    free(Storage);
}

static int
WriteBuiltInFixture(BOOLEAN MainSequence, BOOLEAN Varying)
{
    PS4_TEST_H264_AU Au = {.SliceAnnexB = Ps4UvdTestIdrSlice};
    PS4_UVD_H264_SESSION Session;

    if (MainSequence)
    {
        for (ULONG Index = 0; Index < PS4_UVD_TEST_MAIN_PICTURES; ++Index)
        {
            Au.SliceAnnexB = Ps4UvdBuildTestMainPicture(Index, Varying, &Au.Picture);
            WriteDecodeFixture(&Au, &Session, Index + 1);
        }
    }
    else
    {
        Ps4UvdBuildTestIdrPicture(&Au.Picture);
        WriteDecodeFixture(&Au, &Session, 1);
    }
    for (ULONG Index = 0; Index < (Varying ? PS4_UVD_TEST_MAIN_PICTURES : 1); ++Index)
        for (ULONG Plane = 0; Plane < 2; ++Plane)
            for (ULONG Y = 0; Y < (Plane == 0 ? 180 : 90); ++Y)
                for (ULONG X = 0; X < 320; ++X)
                    CHECK(putchar(Varying ? Ps4UvdTestVaryingMainPixel(Index, Plane, X) :
                                          Ps4UvdTestIdrPixel(Plane, X, Y)) != EOF);
    CHECK(fflush(stdout) == 0);
    return EXIT_SUCCESS;
}

static void
CheckDxvaTranslation(void)
{
    PS4_UVD_H264_PICTURE Expected, Actual;
    const UCHAR *Nal = Ps4UvdBuildTestMainPicture(2, TRUE, &Expected);
    UCHAR Bitstream[32] = {0};
    DXVA_PicParams_H264 Params =
    {
        .wFrameWidthInMbsMinus1 = 19, .wFrameHeightInMbsMinus1 = 11,
        .CurrPic = {.bPicEntry = 8}, .num_ref_frames = 4,
        .chroma_format_idc = 1, .frame_mbs_only_flag = 1, .MbsConsecutiveFlag = 1,
        .RefPicFlag = 1,
        .weighted_pred_flag = 1, .weighted_bipred_idc = 2,
        .entropy_coding_mode_flag = 1, .deblocking_filter_control_present_flag = 1,
        .direct_8x8_inference_flag = 1, .pic_init_qp_minus26 = -10,
        .chroma_qp_index_offset = -2, .second_chroma_qp_index_offset = -2,
        .log2_max_pic_order_cnt_lsb_minus4 = 2, .frame_num = 2,
        .CurrFieldOrderCnt = {2, 2}
    };
    DXVA_Qmatrix_H264 Matrices;
    DXVA_Slice_H264_Short Slice = {.BSNALunitDataLocation = 3, .SliceBytesInBuffer = Expected.BitstreamBytes};
    static const UCHAR HeaderPrefix[] = {0, 0, 1, 0x67, 66, 0, 10, 0x50, 0, 0, 0, 1};
    static const UCHAR HeaderSuffix[] = {0, 0, 1, 0x68, 0xe0, 0, 0, 1, 0x68, 0x4a};
    static const UCHAR OtherPpsSlice[] = {0, 0, 1, 0x41, 0x55};
    static const UCHAR AvcPrefix[] = {1, 77, 0x40, 13, 0xff, 0xe2, 0, 5, 0x67, 66, 0, 10, 0x50,
                                      0, sizeof(Sps)};
    static const UCHAR AvcSuffix[] = {2, 0, 2, 0x68, 0xe0, 0, 2, 0x68, 0x4a};
    UCHAR AvcHeader[sizeof(AvcPrefix) + sizeof(Sps) + sizeof(AvcSuffix)];
    UCHAR SequenceHeader[sizeof(HeaderPrefix) + sizeof(Sps) + sizeof(HeaderSuffix)];
    const UCHAR *ActiveSps = NULL;
    ULONG ActiveSpsBytes = 0;
    ULONG Offset = 0;

    memset(&Matrices, 16, sizeof(Matrices));
    memset(Params.RefFrameList, 0xff, sizeof(Params.RefFrameList));
    Params.RefFrameList[0].bPicEntry = 2;
    Params.RefFrameList[5].bPicEntry = 6;
    Params.UsedForReferenceFlags = 3 | (3U << 10);
    Params.FrameNumList[0] = 1;
    Params.FieldOrderCntList[0][0] = Params.FieldOrderCntList[0][1] = 6;
    memcpy(Bitstream + 3, Nal, Expected.BitstreamBytes);

    memcpy(SequenceHeader, HeaderPrefix, sizeof(HeaderPrefix));
    memcpy(SequenceHeader + sizeof(HeaderPrefix), Sps, sizeof(Sps));
    memcpy(SequenceHeader + sizeof(HeaderPrefix) + sizeof(Sps), HeaderSuffix, sizeof(HeaderSuffix));
    CHECK(Ps4UvdSelectH264Sps(SequenceHeader, sizeof(SequenceHeader), Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_SUCCESS);
    CHECK(ActiveSps == SequenceHeader + sizeof(HeaderPrefix) && ActiveSpsBytes == sizeof(Sps));
    CHECK(Ps4UvdTranslateDxvaH264WithSequenceHeader(&Params, &Matrices, SequenceHeader, sizeof(SequenceHeader),
                                                   &Slice, 1, Bitstream, sizeof(Bitstream),
                                                   &Actual, &Offset) == STATUS_SUCCESS);
    CHECK(Offset == 3 && Actual.BitstreamBytes == Expected.BitstreamBytes &&
          Actual.CodedWidth == Expected.CodedWidth && Actual.CodedHeight == Expected.CodedHeight &&
          Actual.PpsFlags == Expected.PpsFlags && Actual.InitQpMinus26 == Expected.InitQpMinus26 &&
          Actual.ProfileIdc == Expected.ProfileIdc && Actual.LevelIdc == Expected.LevelIdc);
    CHECK(memcmp(Actual.Poc, Expected.Poc, sizeof(Expected.Poc)) == 0 &&
          memcmp(Actual.RefPoc, Expected.RefPoc, sizeof(Expected.RefPoc)) == 0 &&
          memcmp(Actual.RefFrameNum, Expected.RefFrameNum, sizeof(Expected.RefFrameNum)) == 0);
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&Actual, Bitstream + Offset, Actual.BitstreamBytes) == STATUS_SUCCESS);
    UCHAR InBand[sizeof(SequenceHeader) + sizeof(Bitstream)];
    _Alignas(DXVA_Slice_H264_Short) UCHAR RawSlice[sizeof(Slice) + 1];
    DXVA_Slice_H264_Short InBandSlice = Slice;
    InBandSlice.BSNALunitDataLocation = sizeof(SequenceHeader);
    memcpy(InBand, SequenceHeader, sizeof(SequenceHeader));
    memcpy(InBand + sizeof(SequenceHeader), Nal, Expected.BitstreamBytes);
    memcpy(RawSlice + 1, &InBandSlice, sizeof(InBandSlice));
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          RawSlice + 1, sizeof(Slice), InBand, sizeof(SequenceHeader) + Expected.BitstreamBytes,
          NULL, 0, &Actual, &Offset) == STATUS_SUCCESS);
    CHECK(Offset == sizeof(SequenceHeader) && Actual.BitstreamBytes == Expected.BitstreamBytes &&
          memcmp(InBand + Offset, Nal, Actual.BitstreamBytes) == 0);
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&Actual, InBand + Offset, Actual.BitstreamBytes) == STATUS_SUCCESS);
    const UCHAR Aud[] = {0, 0, 1, 0x09, 0x10};
    const UCHAR Sei[] = {0, 0, 1, 0x06, 0x06, 0x01, 0xc0, 0x80};
    enum { Framing = sizeof(Aud) + sizeof(SequenceHeader) + sizeof(Sei) };
    UCHAR AnnexB[Framing + sizeof(Bitstream)];
    memcpy(AnnexB, Aud, sizeof(Aud));
    memcpy(AnnexB + sizeof(Aud), SequenceHeader, sizeof(SequenceHeader));
    memcpy(AnnexB + Framing - sizeof(Sei), Sei, sizeof(Sei));
    memcpy(AnnexB + Framing, Nal, Expected.BitstreamBytes);
    InBandSlice.BSNALunitDataLocation = Framing;
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &InBandSlice, sizeof(InBandSlice), AnnexB, Framing + Expected.BitstreamBytes, NULL, 0,
          &Actual, &Offset) == STATUS_SUCCESS && Offset == Framing);
    CHECK(Actual.BitstreamBytes == Expected.BitstreamBytes && memcmp(AnnexB + Offset, Nal, Actual.BitstreamBytes) == 0);
    AnnexB[3] |= 0x20;
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &InBandSlice, sizeof(InBandSlice), AnnexB, Framing + Expected.BitstreamBytes, NULL, 0,
          &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == Framing);
    Offset = sizeof(SequenceHeader);
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          RawSlice + 1, sizeof(Slice) - 1, InBand, sizeof(SequenceHeader) + Expected.BitstreamBytes,
          NULL, 0, &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == sizeof(SequenceHeader));
    InBandSlice.BSNALunitDataLocation = 0;
    UCHAR PaddedVcl[128] = {0};
    memcpy(PaddedVcl, Nal, Expected.BitstreamBytes);
    DXVA_Slice_H264_Short PaddedSlice = {.SliceBytesInBuffer = sizeof(PaddedVcl)};
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &PaddedSlice, sizeof(PaddedSlice), PaddedVcl, sizeof(PaddedVcl), NULL, 0, &Actual, &Offset) ==
          STATUS_SUCCESS && Offset == 0 && Actual.BitstreamBytes == sizeof(PaddedVcl) &&
          Actual.ProfileIdc == 77 && Actual.LevelIdc == 30 && Actual.PpsFlags == Expected.PpsFlags);
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&Actual, PaddedVcl, Actual.BitstreamBytes) == STATUS_SUCCESS);
    DXVA_PicParams_H264 Hd = Params;
    Hd.wFrameWidthInMbsMinus1 = 119;
    Hd.wFrameHeightInMbsMinus1 = 67;
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Hd, sizeof(Hd), &Matrices, sizeof(Matrices),
          &PaddedSlice, sizeof(PaddedSlice), PaddedVcl, sizeof(PaddedVcl), NULL, 0, &Actual, &Offset) ==
          STATUS_NOT_SUPPORTED);
    Hd.MinLumaBipredSize8x8Flag = 1;
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Hd, sizeof(Hd), &Matrices, sizeof(Matrices),
          &PaddedSlice, sizeof(PaddedSlice), PaddedVcl, sizeof(PaddedVcl), NULL, 0, &Actual, &Offset) ==
          STATUS_SUCCESS && Actual.CodedWidth == 1920 && Actual.CodedHeight == 1088 && Actual.LevelIdc == 41);
    Hd.num_ref_frames = 5;
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Hd, sizeof(Hd), &Matrices, sizeof(Matrices),
          &PaddedSlice, sizeof(PaddedSlice), PaddedVcl, sizeof(PaddedVcl), NULL, 0, &Actual, &Offset) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Ps4UvdTranslateDxvaH264Buffers(&Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &Slice, sizeof(Slice), Bitstream, sizeof(Bitstream), SequenceHeader, sizeof(SequenceHeader),
          &Actual, &Offset) == STATUS_SUCCESS && Offset == 3);

    UCHAR SavedSequence[sizeof(SequenceHeader)];
    PS4_UVD_DXVA_SEQUENCE Sequence = {.Data = SavedSequence, .Capacity = sizeof(SavedSequence)};
    CHECK(Ps4UvdTranslateDxvaH264Frame(&Sequence, &Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &InBandSlice, sizeof(InBandSlice), Nal, Expected.BitstreamBytes, NULL, 0, &Actual, &Offset) ==
          STATUS_SUCCESS && Sequence.Bytes == 0);
    CHECK(Ps4UvdTranslateDxvaH264Frame(&Sequence, &Params, sizeof(Params), &Matrices, sizeof(Matrices),
          RawSlice + 1, sizeof(Slice), InBand, sizeof(SequenceHeader) + Expected.BitstreamBytes,
          NULL, 0, &Actual, &Offset) == STATUS_SUCCESS && Sequence.Bytes == sizeof(SavedSequence));
    memset(InBand, 0, sizeof(SequenceHeader));
    CHECK(Ps4UvdTranslateDxvaH264Frame(&Sequence, &Params, sizeof(Params), &Matrices, sizeof(Matrices),
          RawSlice + 1, sizeof(Slice), InBand, sizeof(SequenceHeader) + Expected.BitstreamBytes,
          NULL, 0, &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    CHECK(Sequence.Bytes == sizeof(SavedSequence) && memcmp(Sequence.Data, SequenceHeader, Sequence.Bytes) == 0);
    CHECK(Ps4UvdTranslateDxvaH264Frame(&Sequence, &Params, sizeof(Params), &Matrices, sizeof(Matrices),
          &InBandSlice, sizeof(InBandSlice), Nal, Expected.BitstreamBytes, NULL, 0, &Actual, &Offset) ==
          STATUS_SUCCESS && Offset == 0);

    DXVADDI_DECODEBUFFERDESC Descs[] = {
        {.hBuffer = Bitstream, .CompressedBufferType = D3DDDIFMT_BITSTREAMDATA,
         .DataOffset = 3, .DataSize = Expected.BitstreamBytes},
        {.hBuffer = &Params, .CompressedBufferType = D3DDDIFMT_PICTUREPARAMSDATA, .DataSize = sizeof(Params)},
        {.hBuffer = &InBandSlice, .CompressedBufferType = D3DDDIFMT_SLICECONTROLDATA, .DataSize = sizeof(Slice)},
        {.hBuffer = &Matrices, .CompressedBufferType = D3DDDIFMT_INVERSEQUANTIZATIONDATA, .DataSize = sizeof(Matrices)}
    };
    PS4_UVD_DXVA_MAPPING Maps[] = {
        {Bitstream, sizeof(Bitstream), D3DDDIFMT_BITSTREAMDATA},
        {(const UCHAR *)&Params, sizeof(Params), D3DDDIFMT_PICTUREPARAMSDATA},
        {(const UCHAR *)&InBandSlice, sizeof(InBandSlice), D3DDDIFMT_SLICECONTROLDATA},
        {(const UCHAR *)&Matrices, sizeof(Matrices), D3DDDIFMT_INVERSEQUANTIZATIONDATA}
    };
    const D3DDDIARG_DECODEEXECUTE Execute = {
        .hDecode = &Sequence, .NumCompBuffers = RTL_NUMBER_OF(Descs), .pCompressedBuffers = Descs
    };
    const UCHAR *Vcl = NULL;
    CHECK(Ps4UvdPrepareDxvaH264Execute(&Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps), NULL, 0,
                                      &Actual, &Vcl) == STATUS_SUCCESS && Vcl == Bitstream + 3);
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&Actual, Vcl, Actual.BitstreamBytes) == STATUS_SUCCESS);
    const PS4KMT_UVD_DECODER Decoder = {4, 4};
    UCHAR Packed[24], Surface[44], ExpectedSurface[sizeof(Surface)];
    UCHAR PendingSequence[sizeof(SequenceHeader)];
    PS4_UVD_DXVA_SEQUENCE NewSequence = {.Data = PendingSequence, .Capacity = sizeof(PendingSequence)};
    const PS4_UVD_NV12_MEMORY SurfaceLayout = {sizeof(Surface), 30, 6, 10};
    memset(Surface, 0xCC, sizeof(Surface));
    memset(ExpectedSurface, 0xCC, sizeof(ExpectedSurface));
    DxvaTransportCalls = 0;
    DxvaTransportStatus = STATUS_NOT_SUPPORTED;
    CHECK(Ps4UvdExecuteDxvaH264(&Decoder, &Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps), NULL, 0,
                               Packed, sizeof(Packed) - 1, Surface, &SurfaceLayout) ==
          STATUS_BUFFER_TOO_SMALL && DxvaTransportCalls == 0);
    CHECK(Ps4UvdExecuteDxvaH264(&Decoder, &NewSequence, &Execute, Maps, RTL_NUMBER_OF(Maps),
                               SequenceHeader, sizeof(SequenceHeader),
                               Packed, sizeof(Packed), Surface, &SurfaceLayout) == STATUS_NOT_SUPPORTED);
    CHECK(DxvaTransportCalls == 1 && NewSequence.Bytes == 0 &&
          memcmp(Surface, ExpectedSurface, sizeof(Surface)) == 0);
    DxvaTransportStatus = STATUS_SUCCESS;
    CHECK(Ps4UvdExecuteDxvaH264(&Decoder, &NewSequence, &Execute, Maps, RTL_NUMBER_OF(Maps),
                               SequenceHeader, sizeof(SequenceHeader),
                               Packed, sizeof(Packed), Surface, &SurfaceLayout) == STATUS_SUCCESS);
    CHECK(NewSequence.Bytes == sizeof(SequenceHeader) &&
          memcmp(NewSequence.Data, SequenceHeader, sizeof(SequenceHeader)) == 0);
    for (ULONG Row = 0; Row < 4; ++Row)
        memcpy(ExpectedSurface + Row * 6, Packed + Row * 4, 4);
    for (ULONG Row = 0; Row < 2; ++Row)
        memcpy(ExpectedSurface + 30 + Row * 10, Packed + 16 + Row * 4, 4);
    CHECK(DxvaTransportCalls == 2 && memcmp(Surface, ExpectedSurface, sizeof(Surface)) == 0);
    Maps[0].Bytes = Descs[0].DataOffset + Descs[0].DataSize - 1;
    CHECK(Ps4UvdPrepareDxvaH264Execute(&Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps), NULL, 0,
                                      &Actual, &Vcl) == STATUS_INVALID_PARAMETER && Vcl == Bitstream + 3);
    Maps[0].Bytes = sizeof(Bitstream);
    Descs[0].pCipherCounter = &Sequence;
    CHECK(Ps4UvdPrepareDxvaH264Execute(&Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps), NULL, 0,
                                      &Actual, &Vcl) == STATUS_NOT_SUPPORTED);
    Descs[0] = Descs[1];
    Maps[0] = Maps[1];
    CHECK(Ps4UvdPrepareDxvaH264Execute(&Sequence, &Execute, Maps, RTL_NUMBER_OF(Maps), NULL, 0,
                                      &Actual, &Vcl) == STATUS_INVALID_PARAMETER);

    CHECK(Ps4UvdSelectH264Sps(SequenceHeader, sizeof(SequenceHeader), OtherPpsSlice + 3, 2,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_SUCCESS);
    CHECK(ActiveSps == SequenceHeader + 3 && ActiveSpsBytes == 5);
    memcpy(AvcHeader, AvcPrefix, sizeof(AvcPrefix));
    memcpy(AvcHeader + sizeof(AvcPrefix), Sps, sizeof(Sps));
    memcpy(AvcHeader + sizeof(AvcPrefix) + sizeof(Sps), AvcSuffix, sizeof(AvcSuffix));
    CHECK(Ps4UvdSelectH264Sps(AvcHeader, sizeof(AvcHeader), Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_SUCCESS);
    CHECK(ActiveSps == AvcHeader + sizeof(AvcPrefix) && ActiveSpsBytes == sizeof(Sps));
    Offset = 0;
    CHECK(Ps4UvdTranslateDxvaH264WithSequenceHeader(&Params, &Matrices, AvcHeader, sizeof(AvcHeader),
                                                   &Slice, 1, Bitstream, sizeof(Bitstream),
                                                   &Actual, &Offset) == STATUS_SUCCESS &&
          Offset == 3 && Actual.ProfileIdc == Expected.ProfileIdc && Actual.LevelIdc == Expected.LevelIdc);
    CHECK(Ps4UvdSelectH264Sps(AvcHeader, sizeof(AvcHeader), OtherPpsSlice + 3, 2,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_SUCCESS);
    CHECK(ActiveSps == AvcHeader + 8 && ActiveSpsBytes == 5);
    CHECK(Ps4UvdSelectH264Sps(AvcHeader, sizeof(AvcHeader) - 1, Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_INVALID_PARAMETER);
    AvcHeader[8] = 0x68;
    CHECK(Ps4UvdSelectH264Sps(AvcHeader, sizeof(AvcHeader), Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_INVALID_PARAMETER);
    CHECK(ActiveSps == AvcHeader + 8 && ActiveSpsBytes == 5);
    CHECK(Ps4UvdSelectH264Sps(SequenceHeader, sizeof(HeaderPrefix) + sizeof(Sps), Nal + 4,
                             Expected.BitstreamBytes - 4, &ActiveSps, &ActiveSpsBytes) == STATUS_NOT_SUPPORTED);
    SequenceHeader[sizeof(SequenceHeader) - 1] = 0xe0; /* Duplicate PPS 0. */
    CHECK(Ps4UvdSelectH264Sps(SequenceHeader, sizeof(SequenceHeader), Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_INVALID_PARAMETER);
    CHECK(Ps4UvdSelectH264Sps(SequenceHeader, sizeof(SequenceHeader) - 1, Nal + 4, Expected.BitstreamBytes - 4,
                             &ActiveSps, &ActiveSpsBytes) == STATUS_INVALID_PARAMETER);
    CHECK(ActiveSps == AvcHeader + 8 && ActiveSpsBytes == 5);
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, 4, &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == 3);
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, 5, &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == 3);
    --Params.wFrameWidthInMbsMinus1;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream,
                                 sizeof(Bitstream), &Actual, &Offset) == STATUS_INVALID_PARAMETER &&
          Offset == 3 && Actual.CodedWidth == Expected.CodedWidth);
    ++Params.wFrameWidthInMbsMinus1;
    ++Params.log2_max_pic_order_cnt_lsb_minus4;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream,
                                 sizeof(Bitstream), &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    --Params.log2_max_pic_order_cnt_lsb_minus4;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Nal + 4, Expected.BitstreamBytes - 4, &Slice, 1,
                                 Bitstream, sizeof(Bitstream), &Actual, &Offset) == STATUS_INVALID_PARAMETER);

    DXVA_Slice_H264_Short MixedPpsSlices[] = {Slice,
        {.BSNALunitDataLocation = 3 + Expected.BitstreamBytes, .SliceBytesInBuffer = sizeof(OtherPpsSlice)}};
    memcpy(Bitstream + MixedPpsSlices[1].BSNALunitDataLocation, OtherPpsSlice, sizeof(OtherPpsSlice));
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), MixedPpsSlices, 2,
                                 Bitstream, sizeof(Bitstream), &Actual, &Offset) == STATUS_INVALID_PARAMETER);

    Params.RefPicFlag = 0;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    Params.RefPicFlag = 1;
    Params.RefFrameList[5] = Params.RefFrameList[0];
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    Params.RefFrameList[5].bPicEntry = 6;

    memcpy(Bitstream + 3 + Expected.BitstreamBytes, Nal, Expected.BitstreamBytes);
    Slice.SliceBytesInBuffer *= 2;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    Slice.SliceBytesInBuffer = Expected.BitstreamBytes;
    Bitstream[3 + 4] = 0x67;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_NOT_SUPPORTED);
    Bitstream[3 + 4] = Nal[4];

    Slice.SliceBytesInBuffer = UINT32_MAX;
    Offset = 0;
    CHECK(Ps4UvdTranslateDxvaH264WithSequenceHeader(&Params, &Matrices, SequenceHeader, sizeof(SequenceHeader),
                                                   &Slice, 1, Bitstream, sizeof(Bitstream),
                                                   &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == 0);
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER && Offset == 0);
    Slice.SliceBytesInBuffer = Expected.BitstreamBytes;
    Params.RefFrameList[5].AssociatedFlag = 1;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_NOT_SUPPORTED);
    Params.RefFrameList[5].AssociatedFlag = 0;
    Matrices.bScalingLists4x4[1][3] = 17;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Bitstream, sizeof(Bitstream),
                                 &Actual, &Offset) == STATUS_NOT_SUPPORTED);

    Matrices.bScalingLists4x4[1][3] = 16;
    const UCHAR *Idr = Ps4UvdBuildTestMainPicture(0, TRUE, &Expected);
    Slice.BSNALunitDataLocation = 0;
    Slice.SliceBytesInBuffer = Expected.BitstreamBytes;
    Params.frame_num = 0;
    Params.CurrFieldOrderCnt[0] = Params.CurrFieldOrderCnt[1] = 0;
    Params.IntraPicFlag = 1;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Idr, Expected.BitstreamBytes,
                                 &Actual, &Offset) == STATUS_INVALID_PARAMETER);
    memset(Params.RefFrameList, 0xff, sizeof(Params.RefFrameList));
    Params.UsedForReferenceFlags = 0;
    CHECK(Ps4UvdTranslateDxvaH264(&Params, &Matrices, Sps, sizeof(Sps), &Slice, 1, Idr, Expected.BitstreamBytes,
                                 &Actual, &Offset) == STATUS_SUCCESS && Offset == 0);
}

static int
BuildDecodeFixtures(const char *Path, int Count, char **Sizes)
{
    PS4_TEST_H264_STATE State = {0};
    PS4_UVD_H264_SESSION Session;
    FILE *File = fopen(Path, "rb");
    long Size;
    SIZE_T Offset = 0;

    if (File == NULL)
    {
        perror(Path);
        return EXIT_FAILURE;
    }
    CHECK(fseek(File, 0, SEEK_END) == 0);
    Size = ftell(File);
    CHECK(Size > 0 && (unsigned long)Size <= UINT32_MAX);
    CHECK(fseek(File, 0, SEEK_SET) == 0);
    UCHAR *Stream = malloc((size_t)Size);
    CHECK(Stream != NULL);
    CHECK(fread(Stream, 1, (size_t)Size, File) == (size_t)Size && fgetc(File) == EOF && !ferror(File));
    CHECK(fclose(File) == 0);

    for (int Index = 0; Index < Count; ++Index)
    {
        PS4_TEST_H264_AU Au;
        SIZE_T Remaining = (SIZE_T)Size - Offset;
        SIZE_T Bytes = Remaining;

        if (Sizes != NULL)
        {
            char *End;
            unsigned long long Length = strtoull(Sizes[Index], &End, 10);

            if (Sizes[Index][0] < '1' || Sizes[Index][0] > '9' || *End != '\0' || Length > Remaining)
            {
                fprintf(stderr, "%s: invalid byte count for access unit %d\n", Path, Index + 1);
                free(Stream);
                return EXIT_FAILURE;
            }
            Bytes = (SIZE_T)Length;
        }
        if (!Ps4TestReadH264AccessUnit(&State, Stream + Offset, Bytes, &Au))
        {
            if (Sizes == NULL)
                fprintf(stderr, "%s: invalid or unsupported single IDR access unit\n", Path);
            else
                fprintf(stderr, "%s: invalid or unsupported access unit %d\n", Path, Index + 1);
            free(Stream);
            return EXIT_FAILURE;
        }
        if (Au.VisibleWidth != 320 || Au.VisibleHeight != 180 ||
            (Index != 0 && (Au.Picture.CodedWidth != Session.CodedWidth ||
                            Au.Picture.CodedHeight != Session.CodedHeight)))
        {
            fprintf(stderr, "%s: unsupported geometry for access unit %d\n", Path, Index + 1);
            free(Stream);
            return EXIT_FAILURE;
        }
        WriteDecodeFixture(&Au, &Session, Index + 1);
        Offset += Bytes;
    }
    free(Stream);
    if (Offset != (SIZE_T)Size)
    {
        fprintf(stderr, "%s: access units do not cover the complete stream\n", Path);
        return EXIT_FAILURE;
    }
    CHECK(fflush(stdout) == 0);
    return EXIT_SUCCESS;
}

int
main(int Argc, char **Argv)
{
    static const UCHAR Header[] =
    {
        0x38, 0xCB, 0x04, 0x00, 0x20, 0x00, 0x00, 0x00,
        0x01, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
        0x2B, 0x5C, 0x00, 0x01, 0x38, 0xCA, 0x04, 0x00,
        0x00, 0x01, 0x00, 0x00, 0x34, 0x30, 0xBE, 0xC7
    };
    const PS4_UVD_VCPU_LAYOUT *Layout = &Ps4UvdLiverpoolVcpuLayout;

    if (Argc == 2 && strcmp(Argv[1], "--probe-idr") == 0)
        return WriteBuiltInFixture(FALSE, FALSE);
    if (Argc == 2 && strcmp(Argv[1], "--probe-ipbb") == 0)
        return WriteBuiltInFixture(TRUE, FALSE);
    if (Argc == 2 && strcmp(Argv[1], "--probe-ipbb-varying") == 0)
        return WriteBuiltInFixture(TRUE, TRUE);
    if (Argc == 3 && strcmp(Argv[1], "--idr") == 0)
        return BuildDecodeFixtures(Argv[2], 1, NULL);
    if (Argc >= 4 && strcmp(Argv[1], "--sequence") == 0)
        return BuildDecodeFixtures(Argv[2], Argc - 3, Argv + 3);

    CHECK(Layout->CacheOffsetInQwords[0] == 0 &&
          Layout->CacheOffsetInQwords[1] == 0xFA00 &&
          Layout->CacheOffsetInQwords[2] == 0x17A00);
    CHECK(Layout->CacheSizeBytes[0] == 0x7D000 &&
          Layout->CacheSizeBytes[1] == 0x40000 &&
          Layout->CacheSizeBytes[2] == 0x120800);

    if (Argc == 2)
    {
        FILE *File = fopen(Argv[1], "rb");

        if (!File)
        {
            perror(Argv[1]);
            return EXIT_FAILURE;
        }
        CHECK(fread(Firmware, 1, sizeof(Firmware), File) == sizeof(Firmware));
        CHECK(fgetc(File) == EOF && !ferror(File));
        CHECK(fclose(File) == 0);
        CheckBootBuffers();
        return EXIT_SUCCESS;
    }

    CHECK(Argc == 1);
    CheckBootSnapshot();
    CheckRegisterSnapshot();
    CheckQuiesce();
    CheckQuiesceViaIo();
    CheckSrbmResetProbe();
    CheckSrbmTraffic();
    CheckRingEcho();
    CheckAliasEchoPages();
    CheckH264Session();
    CheckH264Decode();
    PS4_UVD_H264_PICTURE MultiSlicePicture;
    Ps4UvdBuildTestMultiSlicePicture(&MultiSlicePicture);
    CHECK(Ps4UvdValidateLiverpoolH264Bitstream(&MultiSlicePicture, Ps4UvdTestMultiSliceIdr,
                                              sizeof(Ps4UvdTestMultiSliceIdr)) == STATUS_SUCCESS);
    CheckDxvaTranslation();
    memcpy(Firmware, Header, sizeof(Header));
    for (size_t Byte = 256; Byte < sizeof(Firmware); ++Byte)
        Firmware[Byte] = (UCHAR)(Byte * 31 + Byte / 256);

    CheckStaging();
    CheckBootBuffers();
    CheckRejected(sizeof(Firmware) - 1, sizeof(Vcpu), STATUS_INVALID_IMAGE_FORMAT);
    CheckRejected(sizeof(Firmware), sizeof(Vcpu) - 2, STATUS_BUFFER_TOO_SMALL);
    Firmware[12] = 4;
    CheckRejected(sizeof(Firmware), sizeof(Vcpu), STATUS_INVALID_IMAGE_FORMAT);
    Firmware[12] = 5;
    Firmware[27] = 0x80;
    CheckRejected(sizeof(Firmware), sizeof(Vcpu), STATUS_INVALID_IMAGE_FORMAT);
    Firmware[27] = 0;
    Firmware[sizeof(Firmware) - 1] ^= 1;
    CheckRejected(sizeof(Firmware), sizeof(Vcpu), STATUS_CRC_ERROR);
    Firmware[sizeof(Firmware) - 1] ^= 1;
    Irql = 2;
    CheckRejected(sizeof(Firmware), sizeof(Vcpu), STATUS_INVALID_DEVICE_STATE);
    CHECK(!DmaAdmissionActive);
    CHECK(DmaAdmissionAcquires == DmaAdmissionReleases);
    return EXIT_SUCCESS;
}
