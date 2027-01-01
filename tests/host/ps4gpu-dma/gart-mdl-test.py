#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
driver = args.root / "drivers/directx/ps4gpu"
source = (driver / "ps4_gmc7.c").read_text()
hw_source = (driver / "ps4_hw.c").read_text()
sdma_source = (driver / "ps4_sdma.c").read_text()
gfx_source = (driver / "ps4_gfx7.c").read_text()
assert "mmCP_VMID_RESET" not in gfx_source
assert not re.search(r"Ps4Gfx7Write32\([^;]*mmCP_VMID_PREEMPT", gfx_source, re.S)
gfx3d_source = (driver / "ps4_gfx3d.c").read_text()
platform = (driver / "platform_ps4gpu.c").read_text()
driver_inf = (driver / "ps4gpu.inf").read_text()
state_core = (driver / "ps4_wddm_state_core.h").read_text()
wddm2 = (args.root / "drivers/directx/ps4softgpu/wddm2.c").read_text()
vidsch = (args.root / "drivers/directx/dxgkrnl/vidsch.c").read_text()
softgpu_caps = (args.root / "drivers/directx/ps4softgpu/softgpu.c").read_text()
softgpu_dma = (args.root / "drivers/directx/ps4softgpu/dma.c").read_text()
reservation = (driver / "ps4_vram_reservation.h").read_text()
registers = (driver / "ps4_gmc7.h").read_text()
uapi = (args.root / "sdk/include/ps4/ps4gpu_uapi.h").read_text()
model = (args.root / "sdk/include/ps4/ps4gpu_model.h").read_text()
kmt_headers = (args.root / "sdk/include/psdk/d3dukmdt.h").read_text()
ddi_headers = (args.root / "sdk/include/ddk/d3dkmddi.h").read_text()
softgpu = (args.root / "drivers/directx/ps4softgpu/softgpu.h").read_text()
uvd_stop = re.search(
    r"^static NTSTATUS\nPs4GpuStopAndReleaseUvdProbe\(.*?^\}",
    platform, re.M | re.S).group()
assert uvd_stop.count("KeBugCheckEx") == 1
assert re.search(
    r"Status != STATUS_SUCCESS[^}]*Buffers->DmaState != Ps4UvdDmaStopped"
    r"[^}]*Buffers->DmaState != Ps4UvdDmaUnarmed[^}]*KeBugCheckEx",
    uvd_stop, re.S)
assert "return Status;" in uvd_stop
assert "UVD stopped but backing release is quarantined" in uvd_stop

assert "UserModeDriverName,%REG_MULTI_SZ%,ps4d3d9.dll,ps4d3d11.dll,ps4d3d11.dll,\"<>\"" in driver_inf
assert "UserModeDriverNameWow,%REG_MULTI_SZ%,ps4d3d9.dll,ps4d3d11.dll,ps4d3d11.dll,\"<>\"" in driver_inf
assert "softgpuum.dll" not in driver_inf and "softgpuum.dll" not in platform
assert "UvdEnableExperimental,%REG_DWORD%,1" in driver_inf
assert "L\"ps4d3d9.dll\\0ps4d3d11.dll\\0ps4d3d11.dll\\0<>\\0\"" in platform
assert "Ps4GpuSetDriverRegValueIfMissing(DriverKey, L\"UvdEnableExperimental\"" in platform

root_publish = re.search(
    r"^VOID\nAPIENTRY\nSoftGpuDdiSetRootPageTable\(.*?^\}", wddm2,
    re.M | re.S)
assert root_publish, "root-page-table DDI is missing"
root_impl = root_publish.group()
assert (root_impl.index("SoftGpuPlatformAcquireRootPageTableLock") <
        root_impl.index("KeAcquireSpinLock(&Device->FenceLock") <
        root_impl.index("SoftGpuPlatformSetRootPageTable") <
        root_impl.rindex("SoftGpuPlatformReleaseRootPageTableLock")), \
    "native root publication must take AllocLock before FenceLock"

virtual_submit = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiSubmitCommandVirtual\(.*?^\}",
    wddm2, re.M | re.S)
assert virtual_submit, "virtual-submit DDI is missing"
assert ".PreemptionCaps.GraphicsPreemptionGranularity =\n" \
       "        D3DKMDT_GRAPHICS_PREEMPTION_DMA_BUFFER_BOUNDARY" in softgpu_caps
assert ".PreemptionCaps.ComputePreemptionGranularity =\n" \
       "        D3DKMDT_COMPUTE_PREEMPTION_NONE" in softgpu_caps
assert "GpuMmuCaps->NoExecuteMemorySupported = 0;" in softgpu_caps, \
       "PS4 native PTEs must not advertise execute permissions they cannot encode"
preempt_ddi = re.search(
    r"^NTSTATUS\nAPIENTRY\nSoftGpuDdiPreemptCommand\(.*?^\}",
    softgpu_dma, re.M | re.S)
assert preempt_ddi, "preempt-command DDI is missing"
preempt_impl = preempt_ddi.group()
assert (preempt_impl.index("Device->Resetting = 1;") <
        preempt_impl.index("KeFlushQueuedDpcs();") <
        preempt_impl.index("SoftGpuPlatformPreemptCommand") <
        preempt_impl.index("Device->Resetting = 0;") <
        preempt_impl.index("DxgkCbQueueDpc")), \
    "preemption must stop software work before KMD reset and queue replay after restart"
virtual_branch = re.search(
    r"if \(Packet->VirtualAddressing\)\s*\{.*?VidSchpSubmitVirtualPacket",
    vidsch, re.S)
assert virtual_branch, "virtual submission branch is missing"
assert re.search(
    r"KeGetCurrentIrql\(\) >= DISPATCH_LEVEL.*?VidSchpReturnClaim.*?"
    r"DxgkQueueEngineKick\(Adapter\)",
    virtual_branch.group(), re.S), \
    "preempted GPUVA replay must be deferred from DPC to a passive worker"
handled_platform = virtual_submit.group()
assert re.search(
    r"KeReleaseSpinLock\(&Device->FenceLock, OldIrql\);\s*"
    r"#if defined\(SOFTGPU_PLATFORM_VIRTUAL_SUBMIT\)\s*\{\s*"
    r"NTSTATUS PlatformStatus =\s*"
    r"SoftGpuPlatformSubmitCommandVirtual",
    handled_platform, re.S), "platform virtual submit must run without FenceLock"
assert re.search(
    r"DmaBufferVirtualAddress == 0[^}]*\{\s*"
    r"KeReleaseSpinLock\(&Device->FenceLock, OldIrql\);\s*"
    r"return STATUS_INVALID_PARAMETER;",
    handled_platform, re.S), "invalid virtual DMA address leaks the device fence lock"

query_start = re.search(r"^NTSTATUS\nSoftGpuPlatformQueryStart\(.*?^\}", platform, re.M | re.S).group()
pci_read = re.search(r"^static BOOLEAN\nPs4GpuReadPciIds\(.*?^\}", platform, re.M | re.S).group()
assert "Context->PciVendorId = 0;" in pci_read and "Context->PciDeviceId = 0;" in pci_read
assert "Ps4GpuCoreLookupPciProfile" in pci_read
assert "hardware acceleration disabled" in pci_read
assert re.search(
    r"if \(!VerifiedPciId \|\|\s*!Ps4GpuCoreIsLiberntTarget"
    r"\(Context->PciVendorId,\s*Context->PciDeviceId\)\).*?"
    r"HwStatus = STATUS_DEVICE_NOT_READY;.*?"
    r"else.*?Ps4HwInit",
    query_start, re.S), "hardware init must require a verified LiberNT target"
start_scanout = re.search(r"^NTSTATUS\nSoftGpuPlatformStartScanout\(.*?^\}", platform, re.M | re.S).group()
reset_opt_in = 'Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"WddmGfxResetProbe", 1)'
assert platform.count(reset_opt_in) == 1
assert re.search(re.escape(reset_opt_in) +
                 r"[^#]+#endif\s+if \(Context->GfxResetProbeArmed\)\s*\{[^}]+\}\s*else if "
                 r"\([^{]+UvdEnableExperimental", query_start), "one-shot probe must take precedence over experimental UVD"
assert (start_scanout.index("GfxResetProbe = Context->GfxResetProbeArmed;") <
        start_scanout.index("Context->GfxResetProbeArmed = FALSE;") <
        start_scanout.index("Ps4Gfx7ProbeResetDrainedRing(") <
        start_scanout.index("Ps4IhEnableInterrupts(")), "consume the in-memory request before exposing WDDM"
assert "!Context->UvdEnabled" in start_scanout and "Ps4UvdDmaStopped" in start_scanout
transfer_opt_in = 'Ps4GpuConsumeProbeOptIn(Device->PhysicalDeviceObject, L"VidMmSdmaTransfer", 9)'
assert start_scanout.count(transfer_opt_in) == 1
assert (start_scanout.index(transfer_opt_in) <
        start_scanout.index("if (!Context->Dce8.Initialized)") <
        start_scanout.index("Ps4WddmDmaInitializeVidMmTransfer(")), "consume transfer opt-in even when scanout or WDDM is unavailable"

fixture = "\n".join(re.findall(
    r"^#define PS4GPU_PCI_(?:VENDOR_AMD|DEVICE_(?:LIVERPOOL_FAT|LIVERPOOL_PLUS|LIVERPOOL_REFRESH|GLADIUS))\b.*$",
    model, re.M))
fixture += "\n" + "\n".join(re.findall(
    r"^#define (?:mm(?:SRBM_GFX_CNTL|CP_HQD_PQ_(?:BASE|BASE_HI|RPTR|WPTR|DOORBELL_CONTROL)|"
    r"CP_HQD_(?:ACTIVE|DEQUEUE_REQUEST)|CP_PQ_WPTR_POLL_CNTL|CP_RB0_(?:RPTR|WPTR)|GRBM_STATUS|"
    r"CP_CPF_(?:BUSY_STAT|STALLED_STAT1)|CP_ROQ_IB[12]_STAT|CP_VMID_PREEMPT)\b|"
    r"SRBM_GFX_CNTL_\w+|GRBM_STATUS_(?:GUI_ACTIVE|CP_BUSY)\b|mmCP_STAT\b|CP_STAT_DMA_PENDING\b|"
    r"mmMC_HUB_MISC_IDLE_STATUS\b|MC_HUB_GFX_CP_PENDING\b|PS4_PCI_DEV_LIVERPOOL_3\b|"
    r"CP_PQ_WPTR_POLL_CNTL_EN\b|CP_HQD_PQ_DOORBELL_CONTROL_EN\b|PS4_GFX7_REG_TIMEOUT_US\b).*$",
    gfx_source, re.M))
fixture += "\n" + "\n".join(re.findall(
    r"^#define (?:mm(?:SRBM_SOFT_RESET|GRBM_SOFT_RESET|GMCON_DEBUG|CP_(?:MEC|ME|RB0)_CNTL|"
    r"RLC_(?:CNTL|PG_CNTL|CGCG_CGLS_CTRL|CGTT_MGCG_OVERRIDE|SERDES_(?:CU|NONCU)_MASTER_BUSY))\b|"
    r"(?:GRBM|SRBM)_SOFT_RESET_\w+|GMCON_DEBUG_GFX_STALL_CLEAR\b|"
    r"CP_(?:ME|MEC)_CNTL_(?:\w+_HALT|HALT_ALL)\b|CP_RB0_CNTL_RB_NO_UPDATE\b|"
    r"RLC_(?:CNTL_ENABLE_F32|CGCG_EN_MASK|CGLS_EN_MASK|PG_GFX_ENABLE_MASK|MGCG_OVERRIDE_MASK|SERDES_NONCU_BUSY_MASK)\b).*$",
    gfx_source, re.M))
fixture += "\n" + re.search(r"^#define mmGRBM_STATUS2 .*$",
                          gfx_source, re.M).group() + "\n"
fixture += "\n" + "\n".join(re.findall(
    r"^#define (?:mmVM_CONTEXT[018]_PAGE_TABLE_(?:START|END)_ADDR|mmVM_CONTEXT[01]_CNTL|"
    r"mmVM_L2_CNTL|mmMC_VM_MX_L1_TLB_CNTL|mmVM_CONTEXTS_DISABLE|VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_[12]_MASK|"
    r"VM_CONTEXT_CNTL__(?:ENABLE_CONTEXT_MASK|PAGE_TABLE_DEPTH__SHIFT|"
    r"PAGE_TABLE_DEPTH_MASK|PAGE_TABLE_BLOCK_SIZE_MASK))\b.*$",
    source, re.M))
fixture += r"""
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
typedef uint64_t ULONGLONG, PFN_NUMBER, *PULONGLONG;
typedef unsigned int UINT, ULONG, *PULONG;
typedef ULONG SOFTGPU_GPUVA_ACCESS;
typedef uintptr_t ULONG_PTR;
typedef size_t SIZE_T;
typedef int64_t LONG64, LONGLONG;
typedef int32_t LONG;
typedef unsigned char BOOLEAN, UCHAR, *PBOOLEAN, *PUCHAR;
typedef int NTSTATUS;
typedef void *HANDLE, *PVOID;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
typedef struct { ULONG MdlFlags, ByteOffset, ByteCount; PFN_NUMBER Pfn[4]; } *PMDL;
typedef struct { ULONGLONG Offset, Size, CpuPhys, GpuMcAddr; } PS4_VRAM_RESERVATION;
typedef struct {
    ULONGLONG Size, CpuPhys, GpuMcAddr;
    ULONG Domain, GartStartPage, PageCount;
    void *CpuVa;
    int CpuVaMapped;
} PS4_GPU_ALLOC, *PPS4_GPU_ALLOC;
typedef struct {
    int Active, RootQuarantined, InFlightSubmits, MutationPending;
    ULONG VmId;
    HANDLE OwnerPid;
    PVOID OwnerDevice;
    ULONGLONG LastGfxFence, LastComputeFence, LastSdmaFence;
    PS4_GPU_ALLOC PageDir, *PageTables;
} PS4_GPU_VM, *PPS4_GPU_VM;
typedef struct {
    int Initialized, GartReady, AllocLock, GartMdlInvalidationFailed;
    BOOLEAN UnsnoopedSlab;
    volatile LONG DmaAdmissionState;
    ULONG PciDeviceId;
    void *GartBitmap;
    ULONG GartUsedPages, GartPeakUsedPages, GartPeakEndPage, GartFailedFits;
    PULONGLONG GartPtVa;
    void *MmioBase;
    ULONG MmioLength;
    ULONGLONG GartMcBase, GartSize, DummyPagePhys;
    PULONG WbVa;
    PS4_GPU_VM Vms[16];
    PS4_GPU_ALLOC IdleVmPageDir;
    PS4_GPU_ALLOC SdmaSelfTestVram, SdmaSelfTestResult;
    PS4_GPU_ALLOC SdmaVmProbeVram, SdmaVmProbeResult;
    PS4_GPU_ALLOC GartPtAlloc, WddmVmProbeGart, GartQuarantinedAlloc;
    PVOID WddmVmProbeSystemPage;
    BOOLEAN UvdAliasVmidReserved;
    PS4_VRAM_RESERVATION WddmVramReserve;
} PS4_GMC7_STATE, *PPS4_GMC7_STATE;
typedef struct {
    BOOLEAN Ready, StartupQueueStopped;
    ULONG Instance, FenceWbSlot, RptrWbSlot, WptrBytes, RingLock, UcodeVersion;
    ULONGLONG NextFence, CompletedFence, LastSubmittedFence, PreviousSubmittedFence;
    ULONGLONG CancelledThroughFence, VidMmWithheldFence;
    ULONG *RingVa;
    struct { const UCHAR *Payload; } Firmware;
} PS4_SDMA_ENGINE, *PPS4_SDMA_ENGINE;
typedef struct {
    ULONGLONG Completed;
    BOOLEAN Initialized;
    PS4_SDMA_ENGINE Engine[2];
    PPS4_GMC7_STATE Gmc;
    ULONG Submits, Vm[6], FailPass, InvalidateFailureAfterPass, FaultPass, RingFlushes;
    struct _PS4_IH_STATE *Ih;
    BOOLEAN Corrupt;
    int SelfTestLock;
    NTSTATUS SelfTestStatus;
    ULONG SelfTestVerifyWord, SelfTestDurationUs;
    ULONGLONG SelfTestFence;
} PS4_SDMA_STATE, *PPS4_SDMA_STATE;
typedef enum {
    Ps4SdmaVidMmNoProbe, Ps4SdmaVidMmBeforeFetch, Ps4SdmaVidMmAfterPrefix
} PS4_SDMA_VIDMM_PROBE;
typedef struct _PS4_IH_VM_FAULT {
    ULONGLONG Count, Address;
    ULONG Status, Client;
    ULONGLONG OverflowCount;
} PS4_IH_VM_FAULT;
typedef struct _PS4_IH_STATE {
    PS4_IH_VM_FAULT Fault, Pending;
    BOOLEAN Initialized, Enabled;
} PS4_IH_STATE, *PPS4_IH_STATE;
typedef struct {
    BOOLEAN Ready;
    ULONG RptrWbSlot, FenceWbSlot, WptrDwords, RingLock;
    ULONGLONG CompletedFence, NextFence, FenceWbGpuAddr;
    PS4_GPU_ALLOC RingAlloc;
    PULONG RingVa;
} PS4_GFX7_RING, *PPS4_GFX7_RING;
typedef struct {
    BOOLEAN Initialized, ComputeQueuePublished, InheritedComputeUnconfirmed, ResetQuarantined;
    BOOLEAN CpReady, RlcReady, MecReady;
    struct { ULONG NumShaderEngines, NumShPerSe; } Config;
    PPS4_GMC7_STATE Gmc;
    PS4_GFX7_RING GfxRing, ComputeRing;
    ULONG ProbeSubmits, ProbeLostFence;
    BOOLEAN ProbeCorrupt;
    int SelfTestLock;
    BOOLEAN SelfTestWritebackHeld;
    ULONG SelfTestWbSlot, SelfTestSentinel, SelfTestDurationUs;
    NTSTATUS SelfTestStatus;
    ULONGLONG SelfTestFence;
} PS4_GFX7_STATE, *PPS4_GFX7_STATE;
#define PS4_HW_MAX_BO_HANDLES 4
#define PS4_HW_MAX_WAIT_TIMEOUT_MS 2
typedef struct {
    int Initialized, BoLock;
    PS4_GMC7_STATE Gmc;
    struct { ULONG MappedVmMask; } Bos[PS4_HW_MAX_BO_HANDLES];
    PS4_GFX7_STATE Gfx;
    PS4_SDMA_STATE Sdma;
    PS4_IH_STATE Ih;
} PS4_HW_STATE, *PPS4_HW_STATE;
#define _In_
#define _In_z_
#define _In_opt_
#define RTL_NUMBER_OF(a) (sizeof(a) / sizeof(*(a)))
#define _Inout_
#define _Out_
#define _Out_opt_
#define _Out_writes_(n)
#define Executive 0
#define KernelMode 0
#define FALSE 0
#define TRUE 1
#define PAGE_SHIFT 12
#define PAGE_SIZE (1U << PAGE_SHIFT)
#define MDL_PAGES_LOCKED 2
#define MDL_SOURCE_IS_NONPAGED_POOL 4
#define MDL_IO_SPACE 8
#define STATUS_SUCCESS 0
#define STATUS_INVALID_PARAMETER (-1)
#define STATUS_INVALID_ADDRESS (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define STATUS_INSUFFICIENT_RESOURCES (-4)
#define STATUS_IO_TIMEOUT (-5)
#define STATUS_DEVICE_NOT_CONNECTED (-6)
#define STATUS_DEVICE_HARDWARE_ERROR (-7)
#define STATUS_INVALID_HANDLE (-8)
#define STATUS_IO_DEVICE_ERROR (-9)
#define STATUS_DEVICE_BUSY (-10)
#define STATUS_ACCESS_DENIED (-11)
#define STATUS_NOT_SUPPORTED (-12)
#define STATUS_INVALID_DEVICE_STATE (-13)
#define STATUS_DEVICE_CONFIGURATION_ERROR (-14)
#define STATUS_DATA_ERROR (-15)
#define STATUS_UNSUCCESSFUL (-16)
#define STATUS_PENDING 0x103
#define PLUGPLAY_REGKEY_DRIVER 1
#define KEY_SET_VALUE 2
#define REG_BINARY 3
#define RTL_CONSTANT_STRING(value) {value}
#define NonPagedPool 0
#define NonPagedPoolNx 0
#define PS4_VM_POOL_TAG 0
#define PS4GPU_TAG 0
#define PS4_UVD_ALIAS_VMID 15
#define ExAllocatePoolWithTag(pool, bytes, tag) malloc(bytes)
#define ExAllocatePoolZero(pool, bytes, tag) calloc(1, bytes)
#define ExFreePoolWithTag(ptr, tag) free(ptr)
#define MAXULONG UINT32_MAX
#define MAXULONG_PTR UINTPTR_MAX
#define MAXULONGLONG UINT64_MAX
#define mmVM_INVALIDATE_RESPONSE 1
#define mmVM_INVALIDATE_REQUEST 2
#define NT_SUCCESS(x) ((x) >= 0)
#define PS4_GMC7_GART_PAGE_COUNT 8
#define PS4_GMC7_GART_SIZE_BYTES (PS4_GMC7_GART_PAGE_COUNT * PAGE_SIZE)
#define ASSERT(p) assert(p)
#define RtlZeroMemory(p, n) memset(p, 0, n)
#define RtlCopyMemory(d, s, n) memcpy(d, s, n)
#define MmGetMdlByteOffset(p) ((p)->ByteOffset)
#define MmGetMdlByteCount(p) ((p)->ByteCount)
#define MmGetMdlPfnArray(p) ((p)->Pfn)
#define KeWaitForSingleObject(lock, ...) (++*(lock))
#define KeReleaseMutex(lock, ...) (--*(lock))
#define PASSIVE_LEVEL 0
#define DISPATCH_LEVEL 2
static int CurrentIrql;
#define KeGetCurrentIrql() CurrentIrql
#define KeDelayExecutionThread(mode, alert, interval) do { \
        assert((interval)->QuadPart == -10000 && CurrentIrql < DISPATCH_LEVEL); \
        TlbSleepTick(); \
    } while (0)
static void TlbSleepTick(void);
static unsigned Reserves, Flushes, InvalidateFails, Freed, TlbResponse, TlbRequests;
static unsigned DeliverLateVmId0ResponseAtRequest;
static unsigned FailTlbRequest, IsolationInvalidateCount;
static struct { ULONG Mask, Root1, Root2; } IsolationInvalidates[7];
static BOOLEAN CheckIsolation, CorruptInactiveTarget;
static unsigned IgnoreAcknowledge, Stalls, ExpectedInvalidateMask;
static ULONG SdmaRegisters[0x3700], SdmaResetEdges, DropSdmaResetEdge, ExpectedSdmaResetMask;
static ULONG GfxRegisters[0x3700], GfxBank, BlockGfxSelect, BlockGfxRestore;
static ULONG GfxFrontendReads;
static ULONG GfxResetEdges, DropGfxResetReg, DropGfxResetValue, HubAfterGfxReset;
static ULONG PfpHaltEdges, PfpResumeEdges;
static ULONG LoseGfxStallAt;
static BOOLEAN DropGfxRehalt;
static BOOLEAN GfxSelectorEcho;
static BOOLEAN BlockGfxPollDisable, BlockGfxDoorbellDisable, BlockGfxDequeue;
static unsigned GfxDequeues;
static ULONG GfxActive[2], GfxPoll[2], GfxDoorbell[2];
static ULONG ProbeStuckGfxRing, ProbeStuckGfxDma, ProbeStuckGfxHub, ProbeLateGfxFence;
static ULONGLONG GfxQueueBase[2];
static ULONG RootPfns[16], RootWrites, VramFrees;
static ULONG ProbeVmRegisters[0x1413];
static ULONG GarlicFlushes, GarlicLastTlbRequest, GarlicLastHdpFlush;
static BOOLEAN FailGarlicRead, CheckGarlicOrder, GarlicWritePending;
static BOOLEAN DropContextDisableRestore;
static BOOLEAN DropContextDisableUnmask, ReapplyIsolationMask, CheckMaskedIsolation;
static const ULONG FirmwareContextDisable = 0x3ffe;
static ULONG Ps4VmBaseReg(ULONG vmid) { return 16 + vmid; }
static int Ps4GartAllocPagesLocked(PPS4_GMC7_STATE gmc, ULONG count, ULONG *first)
{
    assert(gmc->AllocLock == 1 && count <= PS4_GMC7_GART_PAGE_COUNT - 1);
    ++Reserves;
    gmc->GartUsedPages += count;
    *first = 1;
    return 1;
}
static BOOLEAN IsGfxFrontendRegister(ULONG reg)
{
    return reg == mmCP_CPF_BUSY_STAT || reg == mmCP_CPF_STALLED_STAT1 ||
           reg == mmCP_ROQ_IB1_STAT || reg == mmCP_ROQ_IB2_STAT || reg == mmCP_VMID_PREEMPT;
}
static ULONG Ps4RegRead32(const volatile void *base, ULONG length, ULONG reg)
{
    assert(base != NULL && length != 0);
    if (base == SdmaRegisters)
    {
        assert(reg < sizeof(SdmaRegisters) / sizeof(*SdmaRegisters));
        return SdmaRegisters[reg];
    }
    if (base == GfxRegisters ||
        (base == RootPfns && (reg == mmCP_RB0_RPTR || reg == mmCP_RB0_WPTR || reg == mmGRBM_STATUS ||
                             reg == mmCP_STAT || reg == mmCP_ME_CNTL || reg == mmMC_HUB_MISC_IDLE_STATUS ||
                             IsGfxFrontendRegister(reg))))
    {
        assert(reg < sizeof(GfxRegisters) / sizeof(*GfxRegisters));
        if (IsGfxFrontendRegister(reg))
            ++GfxFrontendReads;
        if (reg == mmSRBM_GFX_CNTL)
            return GfxSelectorEcho && GfxBank ? 1UL << SRBM_GFX_CNTL_MEID_SHIFT : 0;
        if (reg == mmCP_HQD_PQ_BASE)
            return (ULONG)(GfxQueueBase[GfxBank] >> 8);
        if (reg == mmCP_HQD_PQ_BASE_HI)
            return (ULONG)(GfxQueueBase[GfxBank] >> 40);
        if (reg == mmCP_HQD_ACTIVE)
            return GfxActive[GfxBank];
        if (reg == mmCP_PQ_WPTR_POLL_CNTL)
            return GfxPoll[GfxBank];
        if (reg == mmCP_HQD_PQ_DOORBELL_CONTROL)
            return GfxDoorbell[GfxBank];
        return GfxRegisters[reg];
    }
    if (reg >= 16 && reg < 32)
        return RootPfns[reg - 16];
    if (base == RootPfns && reg >= 32)
    {
        assert(reg < sizeof(ProbeVmRegisters) / sizeof(*ProbeVmRegisters));
        if (reg == mmVM_CONTEXT1_CNTL && GarlicWritePending)
        {
            GarlicWritePending = FALSE;
            if (FailGarlicRead)
                return MAXULONG;
        }
        return ProbeVmRegisters[reg];
    }
    assert(reg == mmVM_INVALIDATE_RESPONSE);
    return TlbResponse;
}
static void Ps4RegWrite32(volatile void *base, ULONG length, ULONG reg, ULONG mask)
{
    assert(base != NULL && length != 0);
    if (base == GfxRegisters || base == RootPfns)
        assert(!IsGfxFrontendRegister(reg));
    if (base == GfxRegisters || (base == RootPfns && reg == mmCP_ME_CNTL))
    {
        if (reg == mmSRBM_GFX_CNTL)
        {
            assert(mask == 0 || mask == 1UL << SRBM_GFX_CNTL_MEID_SHIFT);
            if ((mask && !BlockGfxSelect) || (!mask && !BlockGfxRestore))
                GfxBank = mask != 0;
        }
        else if (reg == mmCP_PQ_WPTR_POLL_CNTL)
        {
            assert(GfxBank == 1);
            if (!BlockGfxPollDisable)
                GfxPoll[GfxBank] = mask;
        }
        else if (reg == mmCP_HQD_PQ_DOORBELL_CONTROL)
        {
            assert(GfxBank == 1);
            if (!BlockGfxDoorbellDisable)
                GfxDoorbell[GfxBank] = mask;
        }
        else if (reg == mmCP_HQD_DEQUEUE_REQUEST)
        {
            assert(GfxBank == 1 && mask == 1);
            assert(!(GfxPoll[1] & CP_PQ_WPTR_POLL_CNTL_EN));
            assert(!(GfxDoorbell[1] & CP_HQD_PQ_DOORBELL_CONTROL_EN));
            ++GfxDequeues;
            if (!BlockGfxDequeue)
                GfxActive[1] = 0;
        }
        else if (reg == mmCP_HQD_PQ_BASE)
            GfxQueueBase[GfxBank] = (GfxQueueBase[GfxBank] & ~0xffffffff00ULL) | ((ULONGLONG)mask << 8);
        else if (reg == mmCP_HQD_PQ_BASE_HI)
        {
            assert(mask <= 0xff);
            GfxQueueBase[GfxBank] = (GfxQueueBase[GfxBank] & 0xffffffffffULL) | ((ULONGLONG)mask << 40);
        }
        else
        {
            assert(reg == mmGRBM_SOFT_RESET || reg == mmSRBM_SOFT_RESET || reg == mmGMCON_DEBUG ||
                   reg == mmRLC_CNTL || reg == mmRLC_PG_CNTL ||
                   reg == mmRLC_CGCG_CGLS_CTRL || reg == mmRLC_CGTT_MGCG_OVERRIDE ||
                   reg == mmCP_MEC_CNTL || reg == mmCP_ME_CNTL || reg == mmCP_RB0_CNTL);
            if (reg == DropGfxResetReg && mask == DropGfxResetValue)
                return;
            if (reg == mmCP_ME_CNTL && GfxResetEdges == 4 && DropGfxRehalt)
                return;
            if (reg == mmCP_ME_CNTL)
            {
                const ULONG old = GfxRegisters[reg];
                if (!(old & CP_ME_CNTL_PFP_HALT) && (mask & CP_ME_CNTL_PFP_HALT))
                    ++PfpHaltEdges;
                if ((old & CP_ME_CNTL_PFP_HALT) && !(mask & CP_ME_CNTL_PFP_HALT))
                    ++PfpResumeEdges;
            }
            if ((reg == mmGRBM_SOFT_RESET || reg == mmSRBM_SOFT_RESET) && mask != GfxRegisters[reg])
            {
                assert(GfxRegisters[mmRLC_PG_CNTL] == 0x2);
                assert(GfxRegisters[mmRLC_CGTT_MGCG_OVERRIDE] == MAXULONG);
                ++GfxResetEdges;
                if (reg == mmSRBM_SOFT_RESET && !(mask & SRBM_SOFT_RESET_GRBM_SEM))
                {
                    GfxRegisters[mmCP_ME_CNTL] = GfxRegisters[mmCP_MEC_CNTL] = GfxRegisters[mmCP_RB0_CNTL] = 0;
                    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = HubAfterGfxReset;
                }
            }
            if (reg == mmGMCON_DEBUG && !(mask & GMCON_DEBUG_GFX_STALL_CLEAR) && GfxResetEdges == 4)
            {
                assert((GfxRegisters[mmCP_ME_CNTL] & CP_ME_CNTL_HALT_ALL) == CP_ME_CNTL_HALT_ALL);
                assert((GfxRegisters[mmCP_MEC_CNTL] & CP_MEC_CNTL_HALT_ALL) == CP_MEC_CNTL_HALT_ALL);
                assert(GfxRegisters[mmCP_RB0_CNTL] & CP_RB0_CNTL_RB_NO_UPDATE);
            }
            if (reg != mmGMCON_DEBUG)
                GfxRegisters[reg] = mask;
            else
                /* Liverpool GMCON is self-clearing; model the completed
                 * strobe rather than a latched register bit. */
                GfxRegisters[reg] = mask & ~GMCON_DEBUG_GFX_STALL_CLEAR;
        }
        return;
    }
    if (base == SdmaRegisters)
    {
        assert(reg < sizeof(SdmaRegisters) / sizeof(*SdmaRegisters));
        if (reg == 0x398)
        {
            assert((SdmaRegisters[reg] ^ mask) == ExpectedSdmaResetMask);
            if (++SdmaResetEdges == DropSdmaResetEdge)
                return;
        }
        SdmaRegisters[reg] = mask;
        return;
    }
    if (reg >= 16 && reg < 32)
    {
        RootPfns[reg - 16] = mask;
        ++RootWrites;
        return;
    }
    if (base == RootPfns && reg >= 32)
    {
        assert(reg < sizeof(ProbeVmRegisters) / sizeof(*ProbeVmRegisters));
        if (reg == mmVM_CONTEXTS_DISABLE)
        {
            BOOLEAN masked = (mask & VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK) != 0;
            if ((masked && DropContextDisableRestore) || (!masked && DropContextDisableUnmask))
                return;
        }
        if (reg == 0x1412)
        {
            assert(mask == 1 && !GarlicWritePending && Flushes > GarlicLastHdpFlush);
            GarlicLastHdpFlush = Flushes;
            GarlicLastTlbRequest = TlbRequests;
            GarlicWritePending = TRUE;
            ++GarlicFlushes;
            return;
        }
        ProbeVmRegisters[reg] = mask;
        return;
    }
    assert(mask != 0);
    if (reg == mmVM_INVALIDATE_RESPONSE)
    {
        if (!IgnoreAcknowledge)
            TlbResponse &= ~mask;
    }
    else
    {
        assert(reg == mmVM_INVALIDATE_REQUEST && (IgnoreAcknowledge || !(TlbResponse & mask)));
        assert(!ExpectedInvalidateMask || mask == ExpectedInvalidateMask);
        ++TlbRequests;
        if (CheckIsolation)
        {
            assert(IsolationInvalidateCount < sizeof(IsolationInvalidates) / sizeof(*IsolationInvalidates));
            IsolationInvalidates[IsolationInvalidateCount++] =
                (typeof(*IsolationInvalidates)){mask, RootPfns[1], RootPfns[2]};
            if (ReapplyIsolationMask && IsolationInvalidateCount == 1)
                ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] = FirmwareContextDisable;
        }
        if (!InvalidateFails && FailTlbRequest != TlbRequests)
            TlbResponse |= mask;
    }
}
static ULONGLONG KeQueryInterruptTime(void)
{
    static ULONGLONG now;
    return now += 10000;
}
static unsigned TlbSleeps, AcknowledgeAfterSleeps;
static void TlbSleepTick(void)
{
    ++TlbSleeps;
    if (AcknowledgeAfterSleeps && --AcknowledgeAfterSleeps == 0)
        TlbResponse |= 1;
}
static void KeStallExecutionProcessor(ULONG us)
{
    assert(us == 1 || us == 10 || us == 50 || us == 100);
    if (us == 1 && DeliverLateVmId0ResponseAtRequest &&
        TlbRequests == DeliverLateVmId0ResponseAtRequest)
    {
        assert(InvalidateFails && !(TlbResponse & 1));
        TlbResponse |= 1;
        DeliverLateVmId0ResponseAtRequest = 0;
    }
    if (us == 100 && LoseGfxStallAt == GfxResetEdges + 1 &&
        (GfxRegisters[mmGMCON_DEBUG] & GMCON_DEBUG_GFX_STALL_CLEAR))
    {
        GfxRegisters[mmGMCON_DEBUG] &= ~GMCON_DEBUG_GFX_STALL_CLEAR;
        LoseGfxStallAt = 0;
    }
    ++Stalls;
}
static ULONG ProbeVramReadback[PAGE_SIZE / sizeof(ULONG)];
static ULONG *ProbeVramTarget;
static PPS4_GMC7_STATE ProbeVramGmc;
static const ULONGLONG *PendingNativePde, *PendingNativeLeaf;
static BOOLEAN NativeLeafFlushedBeforePublish;
static void Ps4Gmc7FlushHdp(PPS4_GMC7_STATE gmc)
{
    assert(gmc->AllocLock == 1 || gmc->WddmVramReserve.Size != 0);
    if (ProbeVramTarget != NULL)
    {
        assert(gmc == ProbeVramGmc);
        memcpy(ProbeVramTarget, ProbeVramReadback, sizeof(ProbeVramReadback));
        ProbeVramTarget = NULL;
    }
    if (PendingNativePde != NULL)
    {
        for (ULONG i = 0; i < PAGE_SIZE / sizeof(*PendingNativeLeaf); ++i)
            assert(PendingNativeLeaf[i] == 0);
        if (*PendingNativePde == 0)
            NativeLeafFlushedBeforePublish = TRUE;
        else
            assert(NativeLeafFlushedBeforePublish);
    }
    ++Flushes;
}
static BOOLEAN Ps4Gmc7AcquireDmaAdmission(PPS4_GMC7_STATE gmc)
{ return gmc != NULL && !gmc->GartMdlInvalidationFailed; }
static NTSTATUS Ps4Gmc7AcquireDmaAdmissionStatus(PPS4_GMC7_STATE gmc)
{
    if (Ps4Gmc7AcquireDmaAdmission(gmc))
        return STATUS_SUCCESS;
    return gmc != NULL && !gmc->GartMdlInvalidationFailed
        ? STATUS_DEVICE_BUSY : STATUS_DEVICE_NOT_READY;
}
static void Ps4Gmc7ReleaseDmaAdmission(PPS4_GMC7_STATE gmc) { (void)gmc; }
static BOOLEAN Ps4Gmc7SealDmaAdmission(PPS4_GMC7_STATE gmc)
{ return gmc != NULL && !gmc->GartMdlInvalidationFailed; }
static void Ps4Gmc7UnsealDmaAdmission(PPS4_GMC7_STATE gmc) { (void)gmc; }
static ULONGLONG Ps4Gmc7MakeDummyPte(ULONGLONG phys) { return phys | 1; }
static void Ps4GartBitClear(void *bits, ULONG page)
{
    assert(bits != NULL && (page == 1 || page == 2));
    ++Freed;
}
static void CheckGpuLog(const char *format, ...) { assert(format != NULL); }
#define Ps4GpuLog(Level, ...) CheckGpuLog(__VA_ARGS__)
static PPS4_GFX7_STATE GfxSelfTestFixture;
static BOOLEAN FinishGfxSelfTest;
static BOOLEAN BypassGfxHold, LoseGfxRelease;
static unsigned ProbeResetCalls, ProbeRestartCalls;
static const ULONG *ProbeGfxGate;
static const void *HeldGfxSource;
static ULONG *HeldGfxTarget, GfxHoldFlushes;
static NTSTATUS Ps4Gfx7WaitFence(PPS4_GFX7_STATE gfx, BOOLEAN compute, ULONGLONG fence, ULONG ms)
{
    assert(ms <= PS4_HW_MAX_WAIT_TIMEOUT_MS || (!compute && (ms == 50 || ms == 250)));
    if (gfx == GfxSelfTestFixture && FinishGfxSelfTest)
    {
        assert(!compute && gfx->SelfTestLock && fence == gfx->GfxRing.NextFence);
        gfx->GfxRing.CompletedFence = fence;
    }
    if (ProbeGfxGate != NULL)
    {
        assert(!compute && fence == gfx->GfxRing.NextFence &&
               gfx->GfxRing.CompletedFence < fence && (ms == 50 || ms == 250));
        if (*ProbeGfxGate == 0)
            return STATUS_IO_TIMEOUT;
        assert(*ProbeGfxGate == 1 && Flushes > GfxHoldFlushes);
        if (GfxRegisters[mmCP_ME_CNTL] & CP_ME_CNTL_PFP_HALT)
            return STATUS_IO_TIMEOUT;
        ProbeGfxGate = NULL;
        if (LoseGfxRelease)
            return STATUS_IO_TIMEOUT;
        assert(ProbeVramTarget == NULL);
        ProbeVramGmc = gfx->Gmc;
        ProbeVramTarget = HeldGfxTarget;
        memcpy(ProbeVramReadback, HeldGfxSource, PAGE_SIZE);
        GfxRegisters[mmCP_RB0_RPTR] = gfx->GfxRing.WptrDwords;
        gfx->GfxRing.CompletedFence = fence;
    }
    if (!compute && gfx->ProbeSubmits == ProbeLateGfxFence && ProbeLateGfxFence != 0)
    {
        assert(gfx->GfxRing.CompletedFence < fence);
        gfx->Gmc->WbVa[gfx->GfxRing.FenceWbSlot] = (ULONG)fence;
        return STATUS_IO_TIMEOUT;
    }
    return (compute ? gfx->ComputeRing.CompletedFence : gfx->GfxRing.CompletedFence) >= fence ?
        STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}
static NTSTATUS Ps4SdmaWaitFence(PPS4_SDMA_STATE sdma, ULONGLONG fence, ULONG ms)
{
    assert(ms <= PS4_HW_MAX_WAIT_TIMEOUT_MS);
    return sdma->Completed >= fence ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

static ULONGLONG NewTable[512];
static BOOLEAN FailVramAlloc, ProbeRunning;
static unsigned ProbeAllocs;
static NTSTATUS Ps4Gmc7VramAlloc(PPS4_GMC7_STATE gmc, ULONGLONG bytes, ULONG align,
                                BOOLEAN map, PPS4_GPU_ALLOC alloc)
{
    assert(gmc->AllocLock == 0 && bytes % PAGE_SIZE == 0 && align == PAGE_SIZE && map);
    if (FailVramAlloc)
        return STATUS_INSUFFICIENT_RESOURCES;
    alloc->Size = bytes;
    alloc->Domain = 1;
    alloc->GpuMcAddr = 0xf00030000ULL + (ProbeRunning ? ++ProbeAllocs * 8 * PAGE_SIZE : 0);
    alloc->CpuPhys = alloc->GpuMcAddr - 0xf00000000ULL + 0x100000000ULL;
    alloc->CpuVa = bytes == PAGE_SIZE && !ProbeRunning ? NewTable : calloc(1, bytes);
    assert(alloc->CpuVa != NULL);
    return STATUS_SUCCESS;
}
static void Ps4Gmc7VramFree(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC alloc)
{
    assert(gmc->AllocLock == 0 && alloc->Size != 0 && alloc->CpuVa != NULL);
    if (alloc->CpuVa != NewTable)
        free(alloc->CpuVa);
    ++VramFrees;
    memset(alloc, 0, sizeof(*alloc));
}
typedef struct { ULONGLONG QuadPart; } PHYSICAL_ADDRESS;
typedef ULONG KIRQL;
typedef struct {
    ULONGLONG StartVirtualAddress;
    ULONGLONG EndVirtualAddress;
} DXGK_BUILDPAGINGBUFFER_FLUSHTLB;
typedef struct _SOFTGPU_DEVICE {
    PVOID PlatformContext;
    PVOID PhysicalDeviceObject;
    PVOID LocalMemory;
    PHYSICAL_ADDRESS FrameBufferPhys, DmaWorkspacePhysical;
    SIZE_T FrameBufferSize, DmaWorkspaceSize, LocalMemorySize;
    ULONG FenceLock;
} SOFTGPU_DEVICE, *PSOFTGPU_DEVICE;
typedef struct {
    ULONG Magic;
    PSOFTGPU_DEVICE Adapter;
    BOOLEAN PagingProcess;
    ULONGLONG NativeRootMcAddress;
} SOFTGPU_PROCESS, *PSOFTGPU_PROCESS;
typedef struct {
    PSOFTGPU_PROCESS Process;
    ULONGLONG NativeRootMcAddress;
} SOFTGPU_CONTEXT, *PSOFTGPU_CONTEXT;
static void KeAcquireSpinLock(ULONG *lock, KIRQL *irql)
{
    assert(!*lock);
    *lock = 1;
    *irql = 0;
}
static void KeReleaseSpinLock(ULONG *lock, KIRQL irql)
{
    assert(*lock && !irql);
    *lock = 0;
}
typedef struct {
    PS4_HW_STATE Hw;
    struct { ULONG Lock; BOOLEAN Initialized, Enabled; LONG64 TdrResets; } WddmDma;
    BOOLEAN StartupDmaQuarantined;
    struct _PS4_WDDM_TABLE_TRACKING *NativeTableTracking;
} PS4GPU_CONTEXT, *PPS4GPU_CONTEXT;
#define SOFTGPU_PROCESS_MAGIC 0x32475053UL
#define PS4GPU_ENABLE_VIDMM_VRAM 1
#define SOFTGPU_PLATFORM_VIRTUAL_SUBMIT 1
#define SoftGpuGpuVaRead 0x1
#define SoftGpuGpuVaWrite 0x2
#define SoftGpuGpuVaExecute 0x4
#define KeMemoryBarrier() ((void)0)
static NTSTATUS Ps4WddmDmaResetFromTimeout(PVOID Wddm, PSOFTGPU_DEVICE Device,
                                           PPS4_GFX7_STATE Gfx, PVOID Sdma)
{
    PPS4GPU_CONTEXT Context = (PPS4GPU_CONTEXT)Device->PlatformContext;
    (void)Sdma;
    ++Context->WddmDma.TdrResets;
    ++ProbeResetCalls;
    if (ProbeGfxGate != NULL)
        *(volatile ULONG *)ProbeGfxGate = 1;
    ProbeGfxGate = NULL;
    Gfx->GfxRing.CompletedFence = Gfx->GfxRing.NextFence;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR];
    (void)Wddm;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4WddmDmaRestartFromTimeout(PVOID Wddm)
{
    (void)Wddm;
    ++ProbeRestartCalls;
    return STATUS_SUCCESS;
}
#define FORCEINLINE static inline
#define SOFTGPU_SEGMENT_ID 1
#define C_ASSERT(p) _Static_assert(p, #p)
#define DXGKDDI_INTERFACE_VERSION_WDDM3_1 1
#define DXGKDDI_INTERFACE_VERSION DXGKDDI_INTERFACE_VERSION_WDDM3_1
typedef ULONGLONG UINT64, D3DGPU_VIRTUAL_ADDRESS;
typedef struct { UINT SegmentId, Padding; UINT64 SegmentOffset; } D3DGPU_PHYSICAL_ADDRESS;
static unsigned char Noncontiguous[2 * PAGE_SIZE];
static _Alignas(PAGE_SIZE) ULONGLONG NativeTable[20 * PAGE_SIZE / sizeof(ULONGLONG)];
#define NATIVE_TABLE_CPU_PHYS 0x13f000000ULL
#define NATIVE_TABLE_MC 0xf3f000000ULL
#define PROBE_SYSTEM_IB_PHYS 0x63000ULL
static PVOID ProbeSystemIb;
static unsigned ProbeSystemFetches;
static unsigned ProbeSystemLeafLookups;
static BOOLEAN BreakSecondTablePage, TableOutsideVram;
static ULONGLONG LastPhysical;
static PHYSICAL_ADDRESS MmGetPhysicalAddress(void *addr)
{
    uintptr_t va = (uintptr_t)addr;
    uintptr_t table = (uintptr_t)NativeTable;
    if (addr == ProbeSystemIb && addr != NULL)
        return (PHYSICAL_ADDRESS){PROBE_SYSTEM_IB_PHYS};
    if (va >= table && va - table < sizeof(NativeTable))
    {
        ULONGLONG offset = va - table;
        if (BreakSecondTablePage && offset == PAGE_SIZE)
            offset += PAGE_SIZE;
        return (PHYSICAL_ADDRESS){(TableOutsideVram ? 0x60000ULL : NATIVE_TABLE_CPU_PHYS) + offset};
    }
    assert(addr == Noncontiguous || addr == Noncontiguous + PAGE_SIZE);
    return (PHYSICAL_ADDRESS){addr == Noncontiguous ? 0x31000 : LastPhysical};
}
"""
fixture += "typedef void VOID;\n"
fixture += state_core + "\n"
fixture += re.search(r"^typedef struct _PS4_WDDM_TABLE_TRACKING.*?^} PS4_WDDM_TABLE_TRACKING;",
                     platform, re.M | re.S).group() + "\n"
fixture += re.search(r"^static NTSTATUS\nPs4GpuCreateNativeTableTracking\(.*?^\}",
                     platform, re.M | re.S).group() + "\n"
defines = (
    "PAGE_ADDR_MASK", "VM_PTE_VALID", "VM_PTE_SYSTEM",
    "VM_PTE_SNOOPED", "VM_PTE_READABLE", "VM_PTE_WRITEABLE",
)
for name in defines:
    fixture += re.search(r"^#define PS4_GMC7_" + name + r"\s+[^\n]+",
                         source if not name.startswith("VM_") else registers, re.M).group() + "\n"
for prefix, header, names in (
    ("PS4_GMC7_", source, ("MC_ADDR_LIMIT",)),
    ("PS4_GMC7_", registers, ("MAX_VMIDS", "DMA_MAX_ADDR")),
    ("PS4_GPUVM_", registers, ("PDE_COUNT", "PT_ENTRIES", "WDDM_INDEX_BITS",
                                "WDDM_BYTES", "MAX_BYTES", "MAX_PFN")),
    ("PS4_GPU_ALLOC_DOMAIN_", registers, ("VRAM", "GTT")),
    ("PS4GPU_VM_FLAG_", uapi, ("READABLE", "WRITEABLE", "UNMAP")),
):
    for name in names:
        fixture += re.search(r"^#define " + prefix + name + r"\s+[^\n]+",
                             header, re.M).group() + "\n"
for name in ("TLB_ACK_SPIN_US", "TLB_ACK_SLEEP_MS"):
    fixture += re.search(r"^#define PS4_GMC7_" + name + r"\s+[^\n]+", source, re.M).group() + "\n"
for name in ("ClearTlbResponse", "RequestTlbInvalidate", "InvalidateTlbFresh",
             "FlushGartTlbLocked", "FlushGartTlb", "ConfirmGartTlb"):
    fixture += re.search(r"^(?:static )?(?:NTSTATUS|VOID)\nPs4Gmc7" + name + r"\(.*?^\}",
                         source, re.M | re.S).group().replace("VOID\n", "void\n") + "\n"
for name in ("Pages", "Contiguous", "Mdl"):
    fixture += re.search(r"^(?:static )?NTSTATUS\nPs4Gmc7GartMapExternal" + name +
                         r"\(.*?^\}", source, re.M | re.S).group() + "\n"
fixture += re.search(r"^NTSTATUS\nPs4Gmc7GartUnmapExternal\(.*?^\}",
                     source, re.M | re.S).group() + "\n"
for name in ("DecodeVmAccessFlags", "EncodeVmEntry", "VmBackingPageAddress", "InvalidateVmLocked",
             "SwitchVmRootLocked", "VmidAvailableLocked", "FindFreeVmidLocked", "VmBindReservedRoot",
             "VmInvalidateReservedRoot", "VmReleaseReservedRoot",
             "VmCreate", "VmDestroy", "VmUnmap", "VmMap", "VmUnmapAlloc"):
    fixture += re.search(r"^(?:static )?\w+\nPs4Gmc7" + name + r"\(.*?^\}",
                         source, re.M | re.S).group() + "\n"
for name in ("OwnerMatches", "CleanupOwnerMatches", "WaitVmFences", "WaitVmIdleLocked", "DestroyVmInternal"):
    fixture += re.search(r"^static \w+\nPs4Hw" + name + r"\(.*?^\}",
                         hw_source, re.M | re.S).group() + "\n"
for header, names in (
    (kmt_headers, ("DXGK_PTE_PAGE_SIZE", "DXGK_PTE")),
    (ddi_headers, ("DXGK_PAGETABLEUPDATEMODE", "DXGK_PAGETABLEUPDATEADDRESS",
                   "DXGK_UPDATEPAGETABLEFLAGS", "DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE",
                   "DXGKARG_GETROOTPAGETABLESIZE", "DXGKARG_SETROOTPAGETABLE")),
):
    for name in names:
        fixture += re.search(r"^typedef (?:enum|struct) _" + name + r"\n.*?^} " + name + r";",
                             header, re.M | re.S).group() + "\n"
fixture += re.search(r"^static __inline BOOLEAN\nPs4VramTranslateReservation\(.*?^\}",
                     reservation, re.M | re.S).group() + "\n"
fixture += re.search(r"^FORCEINLINE ULONG\nSoftGpuLocalMemorySegmentId\(.*?^\}",
                     softgpu, re.M | re.S).group().replace("_In_ ", "") + "\n"
for name in ("ResolveNativeTableAddress", "EncodeWddmPte",
             "RelinkNativeRootLeaves", "WriteNativePageTable"):
    function = re.search(r"^static NTSTATUS\nPs4Gpu" + name + r"\(.*?^\}",
                         platform, re.M | re.S).group()
    if name == "WriteNativePageTable":
        function = function.replace(
            "#if defined(SOFTGPU_PLATFORM_VIRTUAL_SUBMIT)", "#if 1", 1)
    fixture += function + "\n"
fixture += re.search(
    r"^BOOLEAN\nSoftGpuPlatformWalkGpuVaPage\(.*?^\}", platform, re.M | re.S
).group() + "\n"
fixture += re.search(
    r"^NTSTATUS\nSoftGpuPlatformFlushTlb\(.*?^\}", platform, re.M | re.S
).group() + "\n"
for name in ("GetRootPageTableSize", "UpdatePageTable", "ReleaseProcessPageTables", "SetRootPageTable"):
    fixture += re.search(r"^\w+\nSoftGpuPlatform" + name + r"\(.*?^\}",
                         platform, re.M | re.S).group() + "\n"

for name in ("OPCODE_COPY", "OPCODE_NOP", "OPCODE_FENCE", "OPCODE_TRAP", "COPY_SUBOP_LINEAR",
             "PKT_COPY_LINEAR_DWORDS", "COPY_MAX_BYTES", "COPY_CHUNK_BYTES",
             "SELFTEST_BYTES", "SELFTEST_PATTERN",
             "SELFTEST_POISON", "SELFTEST_TIMEOUT_MS"):
    fixture += re.search(r"^#define PS4_SDMA_" + name + r"[ \t]+[^\n]+",
                         sdma_source, re.M).group() + "\n"
fixture += re.search(r"^#define PS4_SDMA_PACKET\((?:[^\n]*\\\n)+[^\n]+",
                     sdma_source, re.M).group() + "\n"
fixture += r"""
typedef char CHAR;
typedef struct { const void *Buffer; } UNICODE_STRING;
#define _Out_writes_(n)
typedef struct { ULONG Size; const ULONG *Bits; } RTL_BITMAP;
static void RtlInitializeBitMap(RTL_BITMAP *bitmap, const ULONG *bits, ULONG size)
{
    *bitmap = (RTL_BITMAP){size, bits};
}
static ULONG RtlFindLongestRunClear(const RTL_BITMAP *bitmap, ULONG *start)
{
    ULONG longest = 0, run = 0;
    for (ULONG i = 0; i < bitmap->Size; ++i)
    {
        run = (bitmap->Bits[i >> 5] & (1U << (i & 31))) ? 0 : run + 1;
        if (run > longest)
        {
            longest = run;
            *start = i + 1 - run;
        }
    }
    return longest;
}
enum { MmCached };
#define PS4_GTT_POOL_TAG 1
#define PS4_GMC7_GTT_CONTIG_THRESHOLD (64ULL * 1024ULL)
static PVOID MmAllocateContiguousMemorySpecifyCache(size_t bytes, PHYSICAL_ADDRESS low,
                                                   PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS boundary,
                                                   int cacheType)
{
    assert(!ProbeSystemIb && bytes == PAGE_SIZE && !low.QuadPart && !boundary.QuadPart);
    assert(high.QuadPart >= PROBE_SYSTEM_IB_PHYS + PAGE_SIZE - 1 && cacheType == MmCached);
    ProbeSystemIb = malloc(bytes);
    assert(ProbeSystemIb);
    return ProbeSystemIb;
}

static void MmFreeContiguousMemorySpecifyCache(PVOID page, size_t bytes, int cacheType)
{
    assert(page && page == ProbeSystemIb && bytes == PAGE_SIZE && cacheType == MmCached);
    free(page);
    ProbeSystemIb = NULL;
}
"""
fixture += re.search(r"^NTSTATUS\nPs4Gmc7GttAlloc\(.*?^\}", source, re.M | re.S).group().replace(
    "Ps4Gmc7GttAlloc(", "RealGttAlloc(", 1) + "\n"
fixture += re.search(r"^VOID\nPs4Gmc7GttFree\(.*?^\}", source, re.M | re.S).group().replace(
    "Ps4Gmc7GttFree(", "RealGttFree(", 1) + "\n"
fixture += r"""
static NTSTATUS Ps4Gmc7GttAlloc(PPS4_GMC7_STATE gmc, ULONGLONG bytes, BOOLEAN zero, PPS4_GPU_ALLOC alloc)
{
    assert(gmc->AllocLock == 0 && zero);
    assert(bytes == (alloc == &gmc->WddmVmProbeGart ? 3 : 1) * PAGE_SIZE);
    alloc->Domain = PS4_GPU_ALLOC_DOMAIN_GTT;
    alloc->CpuPhys = 0x31000;
    alloc->GpuMcAddr = gmc->GartMcBase + PAGE_SIZE;
    alloc->Size = bytes;
    alloc->CpuVa = calloc(1, bytes);
    return alloc->CpuVa ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}

static void Ps4Gmc7GttFree(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC alloc)
{
    assert(gmc->AllocLock == 0);
    free(alloc->CpuVa);
    memset(alloc, 0, sizeof(*alloc));
}

typedef struct {
    PPS4_SDMA_STATE Sdma;
    ULONG Pattern;
    BOOLEAN Copy;
} PS4_SDMA_BATCH;
static ULONG SelfTestCommits, SelfTestAborts;
static BOOLEAN FailSelfTestCopy, HoldSelfTestFence;

static LARGE_INTEGER KeQueryPerformanceCounter(LARGE_INTEGER *freq)
{
    freq->QuadPart = 1000000;
    return (LARGE_INTEGER){0};
}
static ULONGLONG Ps4SdmaElapsedUs(LARGE_INTEGER start, LARGE_INTEGER freq)
{
    assert(start.QuadPart == 0 && freq.QuadPart == 1000000);
    return 1;
}
static NTSTATUS Ps4SdmaBatchBegin(PPS4_SDMA_STATE sdma, PS4_SDMA_BATCH *batch)
{
    assert(sdma->SelfTestLock == 1 && sdma->Gmc->AllocLock == 1);
    *batch = (PS4_SDMA_BATCH){.Sdma = sdma};
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaBatchFillLinear(PS4_SDMA_BATCH *batch, ULONGLONG dst, ULONG pattern,
                                       ULONGLONG bytes, BOOLEAN nonblocking)
{
    assert(dst == batch->Sdma->Gmc->SdmaSelfTestVram.GpuMcAddr && bytes == PAGE_SIZE && !nonblocking);
    batch->Pattern = pattern;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaBatchCopyLinear(PS4_SDMA_BATCH *batch, ULONGLONG dst, ULONGLONG src,
                                       ULONGLONG bytes, BOOLEAN nonblocking)
{
    PPS4_GMC7_STATE gmc = batch->Sdma->Gmc;
    assert(dst == gmc->SdmaSelfTestResult.GpuMcAddr && src == gmc->SdmaSelfTestVram.GpuMcAddr);
    assert(batch->Pattern && bytes == PAGE_SIZE && !nonblocking);
    if (FailSelfTestCopy)
        return STATUS_DEVICE_BUSY;
    batch->Copy = TRUE;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaBatchCommit(PS4_SDMA_BATCH *batch, BOOLEAN nonblocking, PULONGLONG fence)
{
    PPS4_SDMA_STATE sdma = batch->Sdma;
    const PS4_GMC7_STATE *gmc = sdma->Gmc;
    ULONG *vram = gmc->SdmaSelfTestVram.CpuVa;
    ULONG *result = gmc->SdmaSelfTestResult.CpuVa;
    assert(batch->Copy && !nonblocking && gmc->AllocLock == 1);
    for (ULONG word = 0; word < PAGE_SIZE / sizeof(*result); ++word)
    {
        assert(vram[word] == PS4_SDMA_SELFTEST_POISON && result[word] == 0);
        result[word] = vram[word] = batch->Pattern;
    }
    *fence = ++SelfTestCommits;
    if (!HoldSelfTestFence)
        sdma->Completed = *fence;
    return STATUS_SUCCESS;
}
static void Ps4SdmaBatchAbort(PS4_SDMA_BATCH *batch)
{
    assert(batch->Pattern && !batch->Copy);
    ++SelfTestAborts;
}

static void *LookupProbeVa(PPS4_GMC7_STATE gmc, ULONG vmid, ULONGLONG va, ULONGLONG access)
{
    const PS4_GPU_ALLOC *scratch = &gmc->WddmVmProbeGart;
    if (scratch->Size != 0)
    {
        assert(vmid <= 1 && gmc->Vms[1].Active == (vmid == 1));
        assert(RootPfns[vmid] == gmc->GartPtAlloc.GpuMcAddr >> PAGE_SHIFT);
        assert(ProbeVmRegisters[mmVM_CONTEXT1_CNTL] ==
               (vmid ? ProbeVmRegisters[mmVM_CONTEXT0_CNTL] : 3));
        if (vmid)
            assert(!(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] & VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK));
        assert(va >= scratch->GpuMcAddr && va - scratch->GpuMcAddr <= scratch->Size - PAGE_SIZE);
        return (PUCHAR)scratch->CpuVa + (va - scratch->GpuMcAddr);
    }
    if (vmid == 0)
    {
        assert(va >= NATIVE_TABLE_MC && va - NATIVE_TABLE_MC <= sizeof(NativeTable) - PAGE_SIZE);
        return (PUCHAR)NativeTable + (va - NATIVE_TABLE_MC);
    }
    const PS4_GPU_VM *vm = &gmc->Vms[vmid];
    const ULONGLONG *pt;
    const PS4_GPU_ALLOC *vram = &gmc->SdmaVmProbeVram;
    const PS4_GPU_ALLOC *result = &gmc->SdmaVmProbeResult;
    assert(vm->Active && !vm->RootQuarantined && gmc->AllocLock == 0);
    assert(RootPfns[vmid] == vm->PageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(va && (va % PAGE_SIZE == 0));
    const ULONGLONG pfn = va / PAGE_SIZE;
    const ULONG dir = pfn / PS4_GPUVM_PT_ENTRIES;
    const ULONG leaf = pfn % PS4_GPUVM_PT_ENTRIES;
    if (vm->PageTables == NULL && ProbeVmRegisters[mmVM_CONTEXT1_CNTL] == 1)
    {
        assert(vmid == 1 && dir == 0 && vm->PageDir.Size == PAGE_SIZE);
        assert(ProbeVmRegisters[mmVM_CONTEXT1_PAGE_TABLE_END_ADDR] == PS4_GPUVM_PT_ENTRIES - 1);
        assert(vm->PageDir.GpuMcAddr == NATIVE_TABLE_MC + 2 * PAGE_SIZE);
        pt = NativeTable + 2 * PAGE_SIZE / sizeof(*pt);
    }
    else if (vm->PageTables == NULL)
    {
        const ULONGLONG *pd = LookupProbeVa(gmc, 0, (ULONGLONG)RootPfns[vmid] << PAGE_SHIFT, 0);
        assert(dir < PS4_GPUVM_PDE_COUNT);
        assert(pd[dir] & PS4_GMC7_VM_PTE_VALID);
        if (pd[dir] & PS4_GMC7_VM_PTE_SYSTEM)
        {
            assert(ProbeSystemIb && pd[dir] ==
                   (PROBE_SYSTEM_IB_PHYS | PS4_GMC7_VM_PTE_VALID |
                    PS4_GMC7_VM_PTE_SYSTEM | PS4_GMC7_VM_PTE_SNOOPED));
            pt = ProbeSystemIb;
            ++ProbeSystemLeafLookups;
        }
        else
        {
            pt = LookupProbeVa(gmc, 0, pd[dir] & PS4_GMC7_PAGE_ADDR_MASK, 0);
        }
    }
    else
    {
        const ULONGLONG *pd = vm->PageDir.CpuVa;
        assert(dir == 0);
        assert(pd[0] == (vm->PageTables[0].GpuMcAddr | PS4_GMC7_VM_PTE_VALID));
        pt = vm->PageTables[0].CpuVa;
    }
    ULONGLONG pte = pt[leaf], address = pte & PS4_GMC7_PAGE_ADDR_MASK;
    assert((pte & (access | PS4_GMC7_VM_PTE_VALID)) == (access | PS4_GMC7_VM_PTE_VALID));
    if (vm->PageTables == NULL)
    {
        if (pte & PS4_GMC7_VM_PTE_SYSTEM)
        {
            assert(ProbeSystemIb && address == PROBE_SYSTEM_IB_PHYS && va == PAGE_SIZE);
            assert((pte & (PS4_GMC7_VM_PTE_SNOOPED | PS4_GMC7_VM_PTE_WRITEABLE)) ==
                   PS4_GMC7_VM_PTE_SNOOPED);
            ++ProbeSystemFetches;
            return ProbeSystemIb;
        }
        assert(address >= NATIVE_TABLE_CPU_PHYS &&
               address - NATIVE_TABLE_CPU_PHYS <= sizeof(NativeTable) - PAGE_SIZE);
        return (PUCHAR)NativeTable + (address - NATIVE_TABLE_CPU_PHYS);
    }
    if (pte & PS4_GMC7_VM_PTE_SYSTEM)
    {
        assert(address == result->CpuPhys && (pte & PS4_GMC7_VM_PTE_SNOOPED));
        return result->CpuVa;
    }
    assert(address >= vram->CpuPhys && address - vram->CpuPhys <= vram->Size - PAGE_SIZE);
    return (PUCHAR)vram->CpuVa + (address - vram->CpuPhys);
}

static ULONG ProbeSdmaOverflowPass, ProbeGfxOverflowPass;
static ULONG ProbeStaleIbRun;

static const ULONG *LookupProbeIb(PPS4_GMC7_STATE gmc, ULONG vmid, ULONGLONG va, ULONG run)
{
    const ULONG *packet = LookupProbeVa(gmc, vmid, va, PS4_GMC7_VM_PTE_READABLE);

    if (CheckIsolation && vmid != 0)
    {
        const ULONG pages[] = {3, 3, 3, 17, 3, 18};
        assert(va == PAGE_SIZE && (const UCHAR *)packet == (const UCHAR *)NativeTable + pages[run] * PAGE_SIZE);
    }
    if (ProbeStaleIbRun != 0 && run == ProbeStaleIbRun)
        return LookupProbeVa(gmc, 0, NATIVE_TABLE_MC + 3 * PAGE_SIZE, 0);
    return packet;
}

static void CheckProbeIsolationCopy(ULONG vmid, ULONG run, ULONGLONG src, ULONGLONG dst,
                                    const void *input, const void *target)
{
    const ULONG sourceVas[] = {2, 2, 2, 4, 2, 5};
    const ULONG sources[] = {4, 4, 5, 10, 5, 12};
    const ULONG targets[] = {6, 6, 6, 11, 6, 13};
    const PUCHAR memory = (PUCHAR)NativeTable;
    const BOOLEAN stale = ProbeStaleIbRun != 0 && run == ProbeStaleIbRun;

    if (!CheckIsolation || vmid == 0)
        return;
    assert(src == (stale ? 2 : sourceVas[run]) * PAGE_SIZE && dst == 3 * PAGE_SIZE);
    assert(input == memory + (stale ? 19 : sources[run]) * PAGE_SIZE);
    assert(target == memory + targets[run] * PAGE_SIZE);
}

static NTSTATUS SubmitModelIb(PPS4_SDMA_STATE sdma, ULONGLONG va, ULONG dwords, ULONG vmid,
                              BOOLEAN flush, PULONGLONG fence)
{
    assert(dwords == 8 && sdma->Submits < RTL_NUMBER_OF(sdma->Vm));
    if (CheckGarlicOrder && vmid != 0)
        assert(!GarlicWritePending && GarlicFlushes == sdma->Submits &&
               TlbRequests == GarlicLastTlbRequest + 1);
    if (sdma->Gmc->WddmVmProbeGart.Size != 0)
        assert(!flush && vmid == sdma->Submits && va == sdma->Gmc->WddmVmProbeGart.GpuMcAddr);
    else if (vmid == 0)
        assert(!flush && sdma->Submits == 0 && va == NATIVE_TABLE_MC + 3 * PAGE_SIZE);
    if (flush)
        ++sdma->RingFlushes;
    const ULONG run = sdma->Submits;
    if (CheckIsolation)
    {
        const ULONG ids[] = {0, 1, 1, 2, 1, 1};
        const ULONG invalidations[] = {0, 1, 2, 3, 3, 5};
        const ULONG idle = sdma->Gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
        const ULONG base = NATIVE_TABLE_MC >> PAGE_SHIFT;

        assert(vmid == ids[run] && IsolationInvalidateCount == invalidations[run]);
        assert(RootPfns[1] == (run == 0 ? idle : run == 5 ? base + 14 : base));
        assert(RootPfns[2] == (run < 3 ? idle : base + 7));
        assert(sdma->Gmc->Vms[1].Active == (run != 0) && sdma->Gmc->Vms[2].Active == (run >= 3));
        if (CheckMaskedIsolation)
            assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == (run == 0 ? FirmwareContextDisable :
                   FirmwareContextDisable & ~(VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_1_MASK |
                                               VM_CONTEXTS_DISABLE__DISABLE_CONTEXT_2_MASK)));
        if (vmid != 0)
            assert(va == PAGE_SIZE);
    }
    sdma->Vm[sdma->Submits++] = vmid;
    *fence = sdma->Submits;
    BOOLEAN negative = sdma->Gmc->WddmVmProbeGart.Size == 0 && vmid != 0 &&
                       (va >= PS4_GPUVM_MAX_BYTES || va == 4 * PAGE_SIZE);
    if (negative)
    {
        assert(vmid == 1 && sdma->Submits == 2 && !flush);
        if (va >= PS4_GPUVM_MAX_BYTES)
        {
            assert(va == PS4_GPUVM_MAX_BYTES + PAGE_SIZE);
            assert(NativeTable[PS4_GPUVM_PDE_COUNT] == 0);
        }
        else
        {
            assert(NativeTable[0] == (NATIVE_TABLE_MC + 2 * PAGE_SIZE + 1));
            assert(NativeTable[PS4_GPUVM_PDE_COUNT + 1] != 0);
            assert(NativeTable[PS4_GPUVM_PDE_COUNT + 4] == 0);
        }
    }
    if (!negative && sdma->FailPass != sdma->Submits)
    {
        const ULONG *packet = LookupProbeIb(sdma->Gmc, vmid, va, run);
        assert(packet[0] == PS4_SDMA_PACKET(PS4_SDMA_OPCODE_COPY, PS4_SDMA_COPY_SUBOP_LINEAR, 0));
        assert(packet[1] == PAGE_SIZE && packet[2] == 0);
        assert(packet[7] == PS4_SDMA_PACKET(PS4_SDMA_OPCODE_NOP, 0, 0));
        ULONGLONG src = packet[3] | ((ULONGLONG)packet[4] << 32);
        ULONGLONG dst = packet[5] | ((ULONGLONG)packet[6] << 32);
        if (sdma->Gmc->WddmVmProbeGart.Size != 0)
            assert(src == va + PAGE_SIZE && dst == va + 2 * PAGE_SIZE);
        else if (vmid == 0)
            assert(src == NATIVE_TABLE_MC + 4 * PAGE_SIZE && dst == NATIVE_TABLE_MC + 6 * PAGE_SIZE);
        ULONG *target = LookupProbeVa(sdma->Gmc, vmid, dst, PS4_GMC7_VM_PTE_WRITEABLE);
        const void *input = LookupProbeVa(sdma->Gmc, vmid, src, PS4_GMC7_VM_PTE_READABLE);
        CheckProbeIsolationCopy(vmid, run, src, dst, input, target);
        if (CorruptInactiveTarget && run == 3)
            ((PUCHAR)NativeTable)[7 * PAGE_SIZE - 1] ^= 1;
        if (vmid == 0 && sdma->Gmc->WddmVmProbeGart.Size == 0)
        {
            assert(ProbeVramTarget == NULL);
            ProbeVramGmc = sdma->Gmc;
            ProbeVramTarget = target;
            target = ProbeVramReadback;
        }
        memcpy(target, input, PAGE_SIZE);
        if (sdma->Corrupt)
            target[PAGE_SIZE / sizeof(*target) - 1] ^= 1;
    }
    if (sdma->FaultPass == sdma->Submits)
    {
        ++sdma->Ih->Pending.Count;
        sdma->Ih->Pending.Address = va;
        sdma->Ih->Pending.Status = 0x02077001;
    }
    if (ProbeSdmaOverflowPass == sdma->Submits)
        ++sdma->Ih->Pending.OverflowCount;
    return STATUS_SUCCESS;
}

static PS4_IH_STATE *ProbeGfxIh;
/* What CP does with an IB behind the unmapped page. */
static enum { FetchStalls, FetchStallsSilently, FetchFaultsElsewhere, FetchFaultsLost,
              FetchSkipped } ProbeFetchFault;

static NTSTATUS Ps4Gfx7SubmitIb(PPS4_GFX7_STATE gfx, BOOLEAN compute, ULONGLONG va, ULONG dwords,
                               ULONG vmid, PULONGLONG fence)
{
    assert((dwords == 8 || dwords == 15) && !compute);
    assert((gfx->ProbeSubmits == 0) == (vmid == 0));
    if (CheckMaskedIsolation)
    {
        const ULONG vmids[] = {0, 1, 1, 2, 1, 1};
        assert(gfx->ProbeSubmits < RTL_NUMBER_OF(vmids) && vmid == vmids[gfx->ProbeSubmits]);
        assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] ==
               (vmid == 0 ? FirmwareContextDisable : FirmwareContextDisable & ~6U));
    }
    if (vmid != 0 && va == 4 * PAGE_SIZE)
    {
        assert(vmid == 1 && dwords == 8 && gfx->ProbeSubmits == 1);
        assert(NativeTable[PS4_GPUVM_PDE_COUNT + 1] != 0 && NativeTable[PS4_GPUVM_PDE_COUNT + 4] == 0);
        *fence = ++gfx->GfxRing.NextFence;
        ++gfx->ProbeSubmits;
        gfx->GfxRing.WptrDwords += dwords;
        GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
        if (ProbeFetchFault != FetchStallsSilently)
        {
            ++ProbeGfxIh->Pending.Count;
            ProbeGfxIh->Pending.Address = va + (ProbeFetchFault == FetchFaultsElsewhere ? PAGE_SIZE : 0);
            if (ProbeFetchFault == FetchFaultsLost)
                ++ProbeGfxIh->Pending.OverflowCount;
        }
        if (ProbeFetchFault == FetchSkipped)
        {
            GfxRegisters[mmCP_RB0_RPTR] = gfx->GfxRing.WptrDwords;
            gfx->GfxRing.CompletedFence = *fence;
        }
        return STATUS_SUCCESS;
    }
    const ULONG *ib = LookupProbeIb(gfx->Gmc, vmid, va, gfx->ProbeSubmits);
    if (dwords == 15)
    {
        assert(ib[0] == 0xc0053c00 && ib[1] == 0x115 &&
               ib[2] == (ULONG)(va + PAGE_SIZE - sizeof(ULONG)) &&
               ib[3] == (ULONG)((va + PAGE_SIZE - sizeof(ULONG)) >> 32) &&
               ib[4] == 1 && ib[5] == MAXULONG && ib[6] == 4);
        ib += 7;
    }
    else
        assert(ib[0] == 0xc0055000);
    assert(ib[0] == 0xc0055000 && ib[1] == 0x80000000 &&
           ib[6] == PAGE_SIZE && ib[7] == 0xffff1000);
    const ULONGLONG src = ib[2] | ((ULONGLONG)ib[3] << 32);
    const ULONGLONG dst = ib[4] | ((ULONGLONG)ib[5] << 32);
    const void *input = LookupProbeVa(gfx->Gmc, vmid, src, PS4_GMC7_VM_PTE_READABLE);
    ULONG *target = LookupProbeVa(gfx->Gmc, vmid, dst, PS4_GMC7_VM_PTE_WRITEABLE);
    CheckProbeIsolationCopy(vmid, gfx->ProbeSubmits, src, dst, input, target);
    *fence = ++gfx->GfxRing.NextFence;
    ++gfx->ProbeSubmits;
    gfx->GfxRing.WptrDwords += dwords;
    GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
    if (dwords == 15)
    {
        const ULONG *gatePage = LookupProbeVa(gfx->Gmc, vmid, va, PS4_GMC7_VM_PTE_READABLE);
        const ULONG *gate = gatePage + (PAGE_SIZE - sizeof(ULONG)) / sizeof(ULONG);
        assert(*gate == 0 && ProbeGfxGate == NULL);
        if (!BypassGfxHold)
        {
            ProbeGfxGate = gate;
            HeldGfxSource = input;
            HeldGfxTarget = target;
            GfxHoldFlushes = Flushes;
            return STATUS_SUCCESS;
        }
    }
    if (gfx->ProbeSubmits != ProbeStuckGfxRing)
        GfxRegisters[mmCP_RB0_RPTR] = gfx->GfxRing.WptrDwords;
    if (gfx->ProbeSubmits == ProbeStuckGfxDma)
        GfxRegisters[mmCP_STAT] = 0x400000;
    if (gfx->ProbeSubmits == ProbeStuckGfxHub)
        GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 1UL << 26;
    if (gfx->ProbeSubmits != gfx->ProbeLostFence)
    {
        if (vmid == 0)
        {
            assert(ProbeVramTarget == NULL);
            ProbeVramGmc = gfx->Gmc;
            ProbeVramTarget = target;
            target = ProbeVramReadback;
        }
        memcpy(target, input, PAGE_SIZE);
        if (CorruptInactiveTarget && gfx->ProbeSubmits == 4)
            ((UCHAR *)NativeTable)[7 * PAGE_SIZE - 1] ^= 1;
        if (gfx->ProbeCorrupt)
            target[PAGE_SIZE / sizeof(*target) - 1] ^= 1;
        gfx->GfxRing.CompletedFence = *fence;
    }
    if (ProbeGfxOverflowPass == gfx->ProbeSubmits)
        ++ProbeGfxIh->Pending.OverflowCount;
    return STATUS_SUCCESS;
}

static const ULONGLONG TableReadbackFence = 0x100;
static BOOLEAN CorruptTableReadback, HoldTableReadbackFence;

static NTSTATUS Ps4SdmaCopyLinear(PPS4_SDMA_STATE sdma, ULONGLONG dst, ULONGLONG src,
                                 ULONG bytes, PULONGLONG fence)
{
    assert(sdma->Submits == 1 && !sdma->Gmc->Vms[1].Active);
    assert(src == NATIVE_TABLE_MC && dst == src + 7 * PAGE_SIZE && bytes == 3 * PAGE_SIZE);
    PUCHAR target = (PUCHAR)NativeTable + (dst - src);
    memcpy(target, NativeTable, bytes);
    if (CorruptTableReadback)
        target[bytes - 1] ^= 1;
    *fence = TableReadbackFence;
    return STATUS_SUCCESS;
}

static NTSTATUS WaitProbeFence(PPS4_SDMA_STATE sdma, ULONGLONG fence, ULONG ms)
{
    if (sdma->SelfTestLock)
    {
        assert(sdma->SelfTestLock == 1 && sdma->Gmc->AllocLock == 0);
        assert(ms == 0 || ms == PS4_SDMA_SELFTEST_TIMEOUT_MS);
        return sdma->Completed >= fence ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
    }
    assert(ms == PS4_SDMA_SELFTEST_TIMEOUT_MS);
    if (fence == TableReadbackFence)
        return HoldTableReadbackFence ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
    assert(fence == sdma->Submits);
    if (sdma->InvalidateFailureAfterPass == fence)
        InvalidateFails = 1;
    return fence == sdma->FailPass ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}
#define Ps4SdmaWaitFence WaitProbeFence
static void Ps4IhGetVmFault(PS4_IH_STATE *ih, PS4_IH_VM_FAULT *out) { *out = ih->Fault; }
static ULONG Ps4IhDrain(PS4_IH_STATE *ih)
{
    ULONG count = (ULONG)ih->Pending.Count;
    ih->Fault.OverflowCount += ih->Pending.OverflowCount;
    ih->Pending.OverflowCount = 0;
    if (count != 0)
    {
        ih->Fault.Count += ih->Pending.Count;
        ih->Fault.Address = ih->Pending.Address;
        ih->Fault.Status = ih->Pending.Status;
        ih->Fault.Client = ih->Pending.Client;
        ih->Pending.Count = 0;
    }
    return count;
}
static ULONG WddmProbeRecord[8], WddmProbeFlushed[8];
static BOOLEAN FailProbeCopyFlush;
static NTSTATUS IoOpenDeviceRegistryKey(PVOID pdo, ULONG type, ULONG access, HANDLE *key)
{
    assert(pdo && type == PLUGPLAY_REGKEY_DRIVER && access == KEY_SET_VALUE);
    *key = WddmProbeRecord;
    return STATUS_SUCCESS;
}
static NTSTATUS ZwSetValueKey(HANDLE key, UNICODE_STRING *name, ULONG title, ULONG type,
                              const void *data, ULONG bytes)
{
    assert(key == WddmProbeRecord && name->Buffer && title == 0 && type == REG_BINARY);
    assert(bytes == sizeof(WddmProbeRecord));
    memcpy(WddmProbeRecord, data, bytes);
    return STATUS_SUCCESS;
}
static NTSTATUS ZwFlushKey(HANDLE key)
{
    assert(key == WddmProbeRecord);
    if (FailProbeCopyFlush && WddmProbeRecord[2] == 2)
        return STATUS_IO_DEVICE_ERROR;
    memcpy(WddmProbeFlushed, WddmProbeRecord, sizeof(WddmProbeFlushed));
    return STATUS_SUCCESS;
}
static void ZwClose(HANDLE key) { assert(key == WddmProbeRecord); }
typedef struct { ULONG Fence; } DXGKARG_SUBMITCOMMAND;
static unsigned WddmDispatches;
static NTSTATUS Ps4WddmDmaSubmitCommand(PVOID wddm, PSOFTGPU_DEVICE device,
                                        const DXGKARG_SUBMITCOMMAND *submit)
{
    assert(wddm && device && submit->Fence);
    ++WddmDispatches;
    return STATUS_SUCCESS;
}
static ULONG RingCommits, ReservedDwords, StartWptrBytes;
static BOOLEAN RingReserveFails;
static inline void Ps4SdmaRingWrite32Locked(PPS4_SDMA_ENGINE eng, ULONG val);
static NTSTATUS Ps4SdmaRingReserveLocked(PPS4_GMC7_STATE gmc, PPS4_SDMA_ENGINE eng, ULONG n, BOOLEAN nonblocking)
{
    assert(gmc && eng->RingLock && !nonblocking);
    ReservedDwords = n;
    StartWptrBytes = eng->WptrBytes;
    return RingReserveFails ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
}
static NTSTATUS Ps4SdmaEmitFenceLocked(PPS4_GMC7_STATE gmc, PPS4_SDMA_ENGINE eng, BOOLEAN trap,
                                      BOOLEAN nonblocking, PULONGLONG fence)
{
    assert(gmc && eng->RingLock && !trap && !nonblocking);
    for (ULONG word = 0; word < 4; ++word)
        Ps4SdmaRingWrite32Locked(eng, MAXULONG);
    *fence = ++eng->NextFence;
    return STATUS_SUCCESS;
}
static void Ps4SdmaCommitRingLocked(PPS4_GMC7_STATE gmc, PPS4_SDMA_ENGINE eng)
{
    assert(gmc && eng->RingLock &&
           eng->WptrBytes == (StartWptrBytes + ReservedDwords * sizeof(ULONG)) % (64U * 1024U));
    ++RingCommits;
}
static NTSTATUS Ps4SdmaWaitForRingSpaceUnlocked(PPS4_SDMA_STATE sdma, const PS4_SDMA_ENGINE *eng,
                                               LARGE_INTEGER start, LARGE_INTEGER freq)
{
    assert(sdma && !eng->RingLock && start.QuadPart == 0 && freq.QuadPart > 0);
    return STATUS_IO_TIMEOUT;
}
"""
for name in ("PS4_PCI_DEV_LIVERPOOL_", "PS4_REG_SRBM_STATUS2", "PS4_SRBM_STATUS2_",
             "PS4_REG_SRBM_SOFT_RESET", "PS4_SRBM_SOFT_RESET_SDMA", "PS4_SDMA_STATUS_",
             "PS4_REG_SDMA0_", "PS4_SDMA0_REG_OFFSET", "PS4_SDMA1_REG_OFFSET",
             "PS4_SDMA_CNTL_", "PS4_SDMA_RB_CNTL_RB_ENABLE", "PS4_SDMA_F32_CNTL_HALT",
             "PS4_SDMA_IB_CNTL_IB_ENABLE", "PS4_SDMA_RING_BYTES_MASK", "PS4_SDMA_RING_BYTE_PTR_MASK",
             "PS4_SDMA_RING_HW_PTR_MASK",
             "PS4_PCI_DEV_GLADIUS", "PS4_SDMA_OPCODE_SRBM_WRITE", "PS4_SDMA_OPCODE_INDIRECT_BUFFER",
             "PS4_SDMA_OPCODE_POLL_REG_MEM", "PS4_SDMA_POLL_REG_MEM_EXTRA_",
             "PS4_SDMA_SRBM_WRITE_ALL_BYTES", "PS4_SDMA_VM_FLUSH_DWORDS",
             "PS4_SDMA_PKT_SRBM_WRITE_DWORDS", "PS4_SDMA_PKT_POLL_REG_MEM_DWORDS",
             "PS4_SDMA_PKT_IB_DWORDS", "PS4_SDMA_PKT_FENCE_DWORDS", "PS4_SDMA_PKT_TRAP_",
             "PS4_SDMA_IB_MAX_DWORDS"):
    fixture += "\n".join(re.findall(r"^#define " + name + r".*$", sdma_source, re.M)) + "\n"
sdma_header = (driver / "ps4_sdma.h").read_text()
fixture += "\n".join(re.findall(r"^#define PS4_SDMA_RING_(?:SIZE_BYTES|DWORDS|MASK)\b.*$", sdma_header, re.M))
fixture += "\n#define PS4_GMC7_WB_SLOTS 32\n"
gfx_header = (driver / "ps4_gfx7.h").read_text()
fixture += "\n".join(re.findall(r"^#define PS4_GFX7_RING_(?:SIZE_BYTES|DWORDS|MASK)\b.*$", gfx_header, re.M))
fixture += "\n" + re.search(r"^#define PS4_GFX7_INVALID_WB_SLOT\b.*$", gfx_source, re.M).group() + "\n"
fixture += r"""
static LONG64 InterlockedCompareExchange64(volatile LONG64 *value, LONG64 next, LONG64 previous)
{
    const LONG64 observed = *value;
    if (previous == observed)
        *value = next;
    return observed;
}
static LONG64 InterlockedExchange64(volatile LONG64 *value, LONG64 next)
{
    const LONG64 observed = *value;
    *value = next;
    return observed;
}
static ULONG AdvanceWbReads, AdvanceWbSlot, AdvanceWbValue;
static ULONG Ps4Gmc7WbRead32(const PS4_GMC7_STATE *gmc, ULONG slot)
{
    if (AdvanceWbReads != 0 && slot == AdvanceWbSlot &&
        --AdvanceWbReads == 0)
        gmc->WbVa[slot] = AdvanceWbValue;
    return gmc->WbVa && slot < PS4_GMC7_WB_SLOTS ? gmc->WbVa[slot] : 0;
}
"""
fixture += "\n".join(re.findall(
    r"^#define (?:PACKET3(?:\(|_NOP\b|_NOP_SINGLE_DW\b|_DMA_DATA\b|_WAIT_REG_MEM\b)|"
    r"DMA_DATA_CP_SYNC\b|WAIT_REG_MEM_(?:FUNCTION|MEM_SPACE|OPERATION|ENGINE)\().*$",
    gfx_source, re.M)) + "\n"
fixture += re.search(r"^typedef struct _PS4_GFX7_COMPUTE_BANK.*?"
                     r"^#define PS4_GFX7_QUEUE_SELECTOR_MASK .*?\n[^\n]+\n",
                     gfx_source, re.M | re.S).group()
fixture += r"""
static void Ps4Gfx7SelectSeSh(PPS4_GMC7_STATE gmc, ULONG se, ULONG sh, ULONG instance)
{
    assert(gmc->MmioBase == GfxRegisters && instance == MAXULONG);
    assert((se == 0 && sh == 0) || (se == MAXULONG && sh == MAXULONG));
}
"""
fixture += re.search(r"^static __inline BOOLEAN\nPs4Gfx7StartupAdmissionBlocked\(.*?^\}",
                     gfx_header, re.M | re.S).group() + "\n"
for name in ("Read32", "Write32", "DelayMs", "SrbmSelect", "ReadBusy", "ReadComputeQueueBase",
             "SelectComputeBank", "SelectOwnedComputeQueue", "RestoreComputeBank",
             "CheckMemoryIdle", "WaitMemoryIdle", "RlcWaitSerdesIdle", "VerifyControl",
             "SetResetControl", "PulseReset", "SetGmconStall", "HaltRb0AndMec",
             "ResetBlocks", "ConfirmRearmFence",
             "StopSelectedComputeQueue", "StopComputeQueue",
             "PrepareComputeQueue", "QueryCompletedFence", "CheckDrained",
             "LogProbeFrontend", "ProbeCopyIb"):
    fixture += re.search(r"^(?:static (?:__inline )?)?\w+\nPs4Gfx7" + name + r"\(.*?^\}",
                         gfx_source, re.M | re.S).group() + "\n"

fixture += r"""
static unsigned GfxGartChecks, FailGfxGartCheck, GfxRearmAttempts, GfxRearmFault;
static NTSTATUS ResetFixtureConfirmGart(PPS4_GMC7_STATE gmc)
{
    assert(gmc->MmioBase == GfxRegisters);
    assert(GfxResetEdges == (GfxGartChecks == 0 ? 0 : 4));
    return ++GfxGartChecks == FailGfxGartCheck ? STATUS_DEVICE_CONFIGURATION_ERROR : STATUS_SUCCESS;
}
static void Ps4Gfx7ProgramGolden(PPS4_GFX7_STATE gfx, BOOLEAN preserve)
{
    assert(preserve && gfx->ResetQuarantined && !gfx->GfxRing.Ready && !gfx->RlcReady &&
           GfxResetEdges == 4 && GfxGartChecks == 2);
}
static void Ps4Gfx7ConstantsInit(PPS4_GFX7_STATE gfx, BOOLEAN preserve)
{
    Ps4Gfx7ProgramGolden(gfx, preserve);
}
static NTSTATUS Ps4Gfx7InitRlc(PPS4_GFX7_STATE gfx, BOOLEAN rearm)
{
    assert(rearm && gfx->ResetQuarantined && !gfx->RlcReady);
    gfx->RlcReady = TRUE;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gfx7InitCpGfx(PPS4_GFX7_STATE gfx, BOOLEAN rearm)
{
    PPS4_GFX7_RING ring = &gfx->GfxRing;

    assert(rearm && gfx->RlcReady && gfx->ResetQuarantined && !ring->Ready &&
           ring->CompletedFence == ring->NextFence);
    ++GfxRearmAttempts;
    if (GfxRearmFault == 1)
        return STATUS_IO_DEVICE_ERROR;

    ++ring->NextFence;
    ring->WptrDwords = 0x400;
    GfxRegisters[mmCP_RB0_WPTR] = GfxRearmFault == 4 ? 0 : ring->WptrDwords;
    GfxRegisters[mmCP_RB0_RPTR] = ring->WptrDwords;
    if (GfxRearmFault != 2)
        gfx->Gmc->WbVa[ring->FenceWbSlot] = (ULONG)ring->NextFence + (GfxRearmFault == 3 ? 1 : 0);
    return STATUS_SUCCESS;
}
#define Ps4Gmc7ConfirmGartForGfxReset ResetFixtureConfirmGart
"""
fixture += re.search(r"^NTSTATUS\nPs4Gfx7ProbeResetDrainedRing\(.*?^\}",
                     gfx_source, re.M | re.S).group() + "\n"
fixture += "#undef Ps4Gmc7ConfirmGartForGfxReset\n"

fixture += re.search(r"^#define PS4_GCN_CS_STORE_PROBE_VALUE\b.*$",
                     (driver / "ps4_gcn_shaders.h").read_text(), re.M).group() + "\n"
fixture += "\n".join(re.findall(r"^#define PS4_GFX3D_STORE_PROBE_(?:CP|WB)_VALUE\b.*$",
                               gfx3d_source, re.M)) + "\n"
fixture += re.search(r"^static __inline ULONG\nPs4FloatToBits\(.*?^\}",
                     gfx3d_source, re.M | re.S).group() + "\n"
fixture += r"""
typedef struct { float X, Y, Z, W, R, G, B, A; } PS4GPU_VERTEX;
typedef struct {
    NTSTATUS RenderStatus, ComputeStatus;
    ULONG RenderDurationUs, ComputeDurationUs, CornerPixelArgb, CenterPixelArgb, ComputeErrors, ComputeElements;
    ULONGLONG RenderFence, ComputeFence;
} PS4GPU_ESCAPE_GFX3D_TEST, *PPS4GPU_ESCAPE_GFX3D_TEST;
typedef struct {
    PPS4_GMC7_STATE Gmc;
    PPS4_GFX7_STATE Gfx;
    BOOLEAN Initialized;
    int SmokeLock;
    PS4_GPU_ALLOC ShaderBo, SmokeRenderBo, SmokeSrcBo, SmokeDstBo;
    NTSTATUS RenderTestStatus, ComputeTestStatus;
    ULONG RenderTestDurationUs, ComputeTestDurationUs, TestCornerPixel, TestCenterPixel;
    ULONG ComputeTestErrors, ComputeTestElements;
    ULONGLONG RenderTestFence, ComputeTestFence;
    PS4_GPU_ALLOC *Allocations[3];
    unsigned Allocs, Frees, Draws, MadCalls, StoreCalls;
    unsigned TimeoutDraw, TimeoutMad, TimeoutStore, FailFreeAt;
    BOOLEAN MecMadPasses, WbUnavailable, RejectStore, WbLive;
    unsigned WbAllocs, WbFrees, WbReads;
    ULONG GpuResult[1024];
    ULONG GpuResultBytes;
    BOOLEAN SrcPublished, DstPublished, ComputeUnretired;
} PS4_GFX3D_STATE, *PPS4_GFX3D_STATE;
static PPS4_GFX3D_STATE Smoke;
#define PS4GPU_DRAW_FLAG_CLEAR_FIRST 1
#define PS4GPU_DRAW_FLAG_WAIT_IDLE 2
#define SMOKE_WB_SLOT 4U
#define SMOKE_WB_GPU (0xf40000000ULL + SMOKE_WB_SLOT * sizeof(ULONG))
static NTSTATUS SmokeWbAlloc(PPS4_GMC7_STATE gmc, PULONG slot)
{
    assert(Smoke->SmokeLock == 1 && Smoke->Gmc == gmc && !Smoke->WbLive);
    ++Smoke->WbAllocs;
    if (Smoke->WbUnavailable)
        return STATUS_INSUFFICIENT_RESOURCES;
    Smoke->WbLive = TRUE;
    *slot = SMOKE_WB_SLOT;
    return STATUS_SUCCESS;
}
static void SmokeWbFree(PPS4_GMC7_STATE gmc, ULONG slot)
{
    assert(Smoke->Gmc == gmc && Smoke->WbLive && slot == SMOKE_WB_SLOT);
    assert(!Smoke->TimeoutStore);
    ++Smoke->WbFrees;
    Smoke->WbLive = FALSE;
}
static ULONGLONG SmokeWbAddr(PPS4_GMC7_STATE gmc, ULONG slot)
{
    assert(Smoke->Gmc == gmc && Smoke->WbLive && slot == SMOKE_WB_SLOT);
    return SMOKE_WB_GPU;
}
static void SmokeWbWrite(PPS4_GMC7_STATE gmc, ULONG slot, ULONG value)
{
    assert(Smoke->Gmc == gmc && Smoke->WbLive && slot == SMOKE_WB_SLOT);
    gmc->WbVa[slot] = value;
}
static ULONG SmokeWbRead(PPS4_GMC7_STATE gmc, ULONG slot)
{
    assert(Smoke->Gmc == gmc && Smoke->WbLive && slot == SMOKE_WB_SLOT);
    assert(!Smoke->TimeoutStore && !Smoke->RejectStore);
    ++Smoke->WbReads;
    return gmc->WbVa[slot];
}
static NTSTATUS SmokeAlloc(PPS4_GMC7_STATE gmc, ULONGLONG size, BOOLEAN zero, PPS4_GPU_ALLOC alloc)
{
    assert(Smoke->SmokeLock == 1 && Smoke->Gmc == gmc && zero && Smoke->Allocs < 3);
    alloc->Size = size;
    alloc->CpuVa = calloc(1, size);
    assert(alloc->CpuVa);
    alloc->GpuMcAddr = Smoke->Allocs + 1;
    Smoke->Allocations[Smoke->Allocs++] = alloc;
    return STATUS_SUCCESS;
}
static void SmokeFree(PPS4_GMC7_STATE gmc, PPS4_GPU_ALLOC alloc)
{
    ++Smoke->Frees;
    if (Smoke->FailFreeAt && Smoke->Frees >= Smoke->FailFreeAt)
        return;
    Ps4Gmc7GttFree(gmc, alloc);
}
static void KeInvalidateRangeAllCaches(PVOID address, ULONG size)
{
    assert(!Smoke->ComputeUnretired);
    if (address == Smoke->Allocations[1]->CpuVa)
    {
        assert(size == sizeof(Smoke->GpuResult) && !Smoke->SrcPublished);
        Smoke->SrcPublished = TRUE;
        return;
    }
    assert(address == Smoke->Allocations[2]->CpuVa);
    assert(size == sizeof(Smoke->GpuResult) || size == 2 * sizeof(ULONG));
    if (Smoke->GpuResultBytes != 0)
    {
        assert(size == Smoke->GpuResultBytes);
        memcpy(address, Smoke->GpuResult, size);
        Smoke->GpuResultBytes = 0;
    }
    else
    {
        assert(!Smoke->DstPublished);
        memcpy(Smoke->GpuResult, address, size);
        Smoke->DstPublished = TRUE;
    }
}
static NTSTATUS Ps4Gfx3dDraw(PPS4_GFX3D_STATE gfx, ULONGLONG addr, ULONG width, ULONG height,
                            ULONG pitch, ULONGLONG texture, ULONG tw, ULONG th, ULONG tp,
                            ULONG clear, ULONG flags, const PS4GPU_VERTEX *verts, ULONG count,
                            PULONGLONG fence, PULONG time)
{
    assert(gfx == Smoke && addr == 1 && width == 64 && height == width && pitch == width);
    assert(!texture && !tw && !th && !tp && flags == 3 && verts && count == 3);
    PULONG result = gfx->Allocations[addr - 1]->CpuVa;
    ++gfx->Draws;
    *fence = 3;
    *time = 1;
    if (gfx->TimeoutDraw)
        return STATUS_IO_TIMEOUT;
    result[2 * width + 2] = clear;
    result[32 * width + 32] = 0xFF7D4043;
    return STATUS_SUCCESS;
}
static NTSTATUS Ps4Gfx3dComputeMadInternal(PPS4_GFX3D_STATE gfx, ULONGLONG src, ULONGLONG dst,
                                          ULONG count, float scale, float bias, BOOLEAN wait,
                                          BOOLEAN force, ULONGLONG control, PULONGLONG fence, PULONG time,
                                          PBOOLEAN isCompute)
{
    assert(isCompute == NULL);
    assert(gfx == Smoke && src == 2 && dst == 3 && wait && fence);
    float *input = gfx->Allocations[src - 1]->CpuVa;
    PULONG result = gfx->GpuResult;
    assert(gfx->SrcPublished && gfx->DstPublished && !gfx->GpuResultBytes);
    gfx->DstPublished = FALSE;
    *fence = 4 + gfx->MadCalls + gfx->StoreCalls;
    if (time)
        *time = 1;
    if (control)
    {
        assert(count == 1 && gfx->WbLive && control == SMOKE_WB_GPU);
        assert(result[0] == 0xdeadbeef && result[1] == 0xdeadbeef);
        assert(gfx->Gmc->WbVa[SMOKE_WB_SLOT] == 0xdeadbeef);
        ++gfx->StoreCalls;
        if (gfx->RejectStore)
        {
            *fence = 0;
            return STATUS_DEVICE_NOT_READY;
        }
        if (gfx->TimeoutStore)
        {
            gfx->ComputeUnretired = TRUE;
            return STATUS_IO_TIMEOUT;
        }
        gfx->Gmc->WbVa[SMOKE_WB_SLOT] = PS4_GFX3D_STORE_PROBE_WB_VALUE;
        /* The retired probe may reach the WB page without reaching Dst. */
    }
    else
    {
        ++gfx->MadCalls;
        if (gfx->TimeoutMad == gfx->MadCalls)
        {
            gfx->ComputeUnretired = TRUE;
            return STATUS_IO_TIMEOUT;
        }
        if (force || !gfx->Gfx->ComputeRing.Ready || gfx->MecMadPasses)
            for (ULONG i = 0; i < count; ++i)
                result[i] = Ps4FloatToBits(input[i] * scale + bias);
        else
            result[1] = PS4_GFX3D_STORE_PROBE_CP_VALUE; /* Must not count as the next IB's write. */
    }
    gfx->GpuResultBytes = (control ? 2 : count) * sizeof(ULONG);
    return STATUS_SUCCESS;
}
#define Ps4Gmc7GttAlloc SmokeAlloc
#define Ps4Gmc7GttFree SmokeFree
#define Ps4Gmc7WbAlloc SmokeWbAlloc
#define Ps4Gmc7WbFree SmokeWbFree
#define Ps4Gmc7WbGpuAddr SmokeWbAddr
#define Ps4Gmc7WbWrite32 SmokeWbWrite
#define Ps4Gmc7WbRead32 SmokeWbRead
"""
for name in ("Ps4ChannelNear", "Ps4Gfx3dLogStoreProbe", "Ps4Gfx3dSmokeTest"):
    fixture += re.search(r"^(?:static )?\w+\n" + name + r"\(.*?^\}",
                         gfx3d_source, re.M | re.S).group() + "\n"
fixture += r"""
#undef Ps4Gmc7GttAlloc
#undef Ps4Gmc7GttFree
#undef Ps4Gmc7WbAlloc
#undef Ps4Gmc7WbFree
#undef Ps4Gmc7WbGpuAddr
#undef Ps4Gmc7WbWrite32
#undef Ps4Gmc7WbRead32
"""
fixture += r"""
static unsigned GfxSelfTestAllocs, GfxSelfTestFrees, GfxSelfTestSubmits;
static BOOLEAN GfxSelfTestSlotLive;
static NTSTATUS Ps4Gmc7WbAlloc(PPS4_GMC7_STATE gmc, PULONG slot)
{
    assert(gmc == GfxSelfTestFixture->Gmc && !GfxSelfTestSlotLive);
    ++GfxSelfTestAllocs;
    GfxSelfTestSlotLive = TRUE;
    *slot = 2;
    return STATUS_SUCCESS;
}
static void Ps4Gmc7WbFree(PPS4_GMC7_STATE gmc, ULONG slot)
{
    assert(gmc == GfxSelfTestFixture->Gmc && slot == 2 && GfxSelfTestSlotLive);
    assert(GfxSelfTestFixture->GfxRing.CompletedFence == GfxSelfTestFixture->GfxRing.NextFence);
    ++GfxSelfTestFrees;
    GfxSelfTestSlotLive = FALSE;
}
static ULONGLONG GfxSelfTestWbAddr(PPS4_GMC7_STATE gmc, ULONG slot)
{
    assert(gmc == GfxSelfTestFixture->Gmc && slot > 0 && slot <= 2);
    return slot * sizeof(ULONG);
}
static void GfxSelfTestWbWrite(PPS4_GMC7_STATE gmc, ULONG slot, ULONG value)
{
    assert(gmc == GfxSelfTestFixture->Gmc && slot == 2 && GfxSelfTestSlotLive);
    gmc->WbVa[slot] = value;
}
static BOOLEAN Ps4Gfx7RingHasSpaceLocked(PPS4_GFX7_STATE gfx, BOOLEAN compute, ULONG dwords)
{
    assert(gfx == GfxSelfTestFixture && !compute && gfx->GfxRing.RingLock && dwords == 32);
    return TRUE;
}
static void Ps4Gfx7EmitWriteMem32(PPS4_GFX7_RING ring, ULONGLONG addr, ULONG data)
{
    assert(ring == &GfxSelfTestFixture->GfxRing && ring->RingLock && addr == 8);
    if (FinishGfxSelfTest)
        GfxSelfTestFixture->Gmc->WbVa[2] = data;
}
static void Ps4Gfx7EmitFence(PPS4_GFX7_RING ring, BOOLEAN compute, ULONGLONG addr, ULONGLONG fence, BOOLEAN trap)
{
    assert(ring == &GfxSelfTestFixture->GfxRing && !compute && !trap && addr == 4 && fence == ring->NextFence + 1);
}
static void Ps4Gfx7RingCommit(PPS4_GFX7_STATE gfx, BOOLEAN compute, ULONGLONG fence)
{
    assert(gfx == GfxSelfTestFixture && !compute && gfx->SelfTestLock && gfx->GfxRing.RingLock);
    gfx->GfxRing.NextFence = fence;
    ++GfxSelfTestSubmits;
}
static LARGE_INTEGER GfxSelfTestCounter(LARGE_INTEGER *freq)
{
    if (freq)
        freq->QuadPart = 1000000;
    return (LARGE_INTEGER){freq ? 1 : 2};
}
#define Ps4Gmc7WbGpuAddr GfxSelfTestWbAddr
#define Ps4Gmc7WbWrite32 GfxSelfTestWbWrite
#define KeQueryPerformanceCounter GfxSelfTestCounter
"""
fixture += re.search(r"^NTSTATUS\nPs4Gfx7SelfTest\(.*?^\}", gfx_source, re.M | re.S).group() + "\n"
fixture += "#undef Ps4Gmc7WbGpuAddr\n#undef Ps4Gmc7WbWrite32\n#undef KeQueryPerformanceCounter\n"
fixture += "\n".join(re.findall(r"^#define (?:PACKET3\(|PACKET3_(?:PFP_SYNC_ME|INDIRECT_BUFFER)\b|"
                                r"INDIRECT_BUFFER_VALID\b).*$", gfx_source, re.M)) + "\n"
fixture += r"""
static ULONG GfxIbWords[6], GfxIbWordCount;
static void Ps4Gfx7RingWrite(PPS4_GFX7_RING ring, ULONG word)
{
    assert(ring->RingLock && GfxIbWordCount < sizeof(GfxIbWords) / sizeof(*GfxIbWords));
    GfxIbWords[GfxIbWordCount++] = word;
}
"""
fixture += re.search(r"^static VOID\nPs4Gfx7EmitIb\(.*?^\}", gfx_source, re.M | re.S).group() + "\n"
fixture += r"""
static void TestGfxTranslatedIbOrdering(void)
{
    PS4_GFX7_RING ring = {.RingLock = 1};
    const ULONG translated[] = {0xc0004200, 0, 0xc0023f00, 0x00001000, 0, 0x01000008};
    const ULONG physical[] = {0xc0023f00, 0xf0001000, 0x000f, 8};
    const ULONG compute[] = {0xc0023f00, 0x00001000, 0, 0x01800008};

    GfxIbWordCount = 0;
    Ps4Gfx7EmitIb(&ring, FALSE, 0x1000, 8, 1);
    assert(GfxIbWordCount == 6 && memcmp(GfxIbWords, translated, sizeof(translated)) == 0);
    GfxIbWordCount = 0;
    Ps4Gfx7EmitIb(&ring, FALSE, 0xff0001000ULL, 8, 0);
    assert(GfxIbWordCount == 4 && memcmp(GfxIbWords, physical, sizeof(physical)) == 0);
    GfxIbWordCount = 0;
    Ps4Gfx7EmitIb(&ring, TRUE, 0x1000, 8, 1);
    assert(GfxIbWordCount == 4 && memcmp(GfxIbWords, compute, sizeof(compute)) == 0);
}
"""

for name in ("RegOffset", "ReadReg", "WriteReg", "HaltInstance", "ReadBusy", "UpdateCompletedFence",
             "CheckQueueStopped", "CanStopQueue", "ResetInstance", "StopQueue", "StopStartupQueue",
             "CheckQueuesDrained", "CheckDrained", "RingWrite32Locked"):
    if name == "ResetInstance":
        pattern = r"^static NTSTATUS\nPs4SdmaResetInstance\([^;]*\)\n\{.*?^\}"
    else:
        pattern = r"^(?:static (?:__inline )?)?\w+\nPs4Sdma" + name + r"\(.*?^\}"
    fixture += re.search(pattern, sdma_source, re.M | re.S).group() + "\n"
fixture += r"""
static unsigned RuntimeRearms, RuntimeLateFence;
static NTSTATUS RuntimeGartStatus;
static NTSTATUS RuntimeConfirmGart(PPS4_GMC7_STATE gmc)
{
    assert(gmc->MmioBase == SdmaRegisters && SdmaResetEdges == 2);
    return RuntimeGartStatus;
}
static void Ps4SdmaProgramMicrocode(const PS4_GMC7_STATE *gmc, const PS4_SDMA_ENGINE *eng)
{
    assert(gmc->MmioBase == SdmaRegisters && eng->Instance == 1 && !eng->Ready);
    assert(SdmaResetEdges == 2 && eng->Firmware.Payload);
}
static void Ps4Gmc7WbWrite32(PPS4_GMC7_STATE gmc, ULONG slot, ULONG value)
{
    assert(slot == 1 && value == 0 && gmc->MmioBase == SdmaRegisters);
}
static void Ps4SdmaProgramInstance(PPS4_GMC7_STATE gmc, PPS4_SDMA_ENGINE eng, BOOLEAN trap)
{
    ULONG *regs = SdmaRegisters + 0x200;
    assert(gmc->MmioBase == SdmaRegisters && eng->Instance == 1 && !eng->Ready);
    assert(!eng->RingVa[0]);
    regs[PS4_REG_SDMA0_F32_CNTL] = 0;
    regs[PS4_REG_SDMA0_GFX_RB_CNTL] = PS4_SDMA_RB_CNTL_RB_ENABLE;
    regs[PS4_REG_SDMA0_GFX_IB_CNTL] = PS4_SDMA_IB_CNTL_IB_ENABLE;
    regs[PS4_REG_SDMA0_GFX_RB_RPTR] = regs[PS4_REG_SDMA0_GFX_RB_WPTR] = 0;
    regs[PS4_REG_SDMA0_CNTL] = trap ? PS4_SDMA_CNTL_TRAP_ENABLE : 0;
    eng->WptrBytes = 0;
    ++RuntimeRearms;
}
static ULONGLONG RuntimeReadFence(const PS4_GMC7_STATE *gmc, PPS4_SDMA_ENGINE eng)
{
    if (RuntimeLateFence && !eng->Ready && SdmaResetEdges == 2)
    {
        assert(gmc->WbVa == SdmaRegisters);
        SdmaRegisters[eng->FenceWbSlot] = RuntimeLateFence;
    }
    return Ps4SdmaUpdateCompletedFence(gmc, eng);
}
#define Ps4Gmc7ConfirmGartTlb RuntimeConfirmGart
#define Ps4SdmaUpdateCompletedFence RuntimeReadFence
"""
fixture += re.search(r"^NTSTATUS\nPs4SdmaRecoverVidMmFence\(.*?^\}", sdma_source, re.M | re.S).group()
fixture += "\n#undef Ps4Gmc7ConfirmGartTlb\n#undef Ps4SdmaUpdateCompletedFence\n"
fixture += "#define Ps4SdmaCommitRingLocked RuntimeCommitRingLocked\n"
fixture += re.search(r"^static VOID\nPs4SdmaCommitRingLocked\(.*?^\}", sdma_source, re.M | re.S).group()
fixture += "\n#undef Ps4SdmaCommitRingLocked\n"
fixture += r"""
static ULONGLONG Ps4Gmc7WbGpuAddr(const PS4_GMC7_STATE *gmc, ULONG slot)
{
    assert(gmc->WbVa == SdmaRegisters && slot < PS4_GMC7_WB_SLOTS);
    return 0xf12340000ULL + slot * sizeof(ULONG);
}
#define Ps4SdmaCommitRingLocked RuntimeCommitRingLocked
#define Ps4SdmaEmitFenceLocked RuntimeEmitFenceLocked
"""
for name in ("BuildCopyLinear", "EmitCopyLinearLocked", "EmitPollMemGeLocked", "EmitFenceLocked",
             "VidMmProbeQueueIdleLocked", "PauseVidMmProbeLocked", "CopyLinearInternal", "CopyLinearOnEngine"):
    fixture += re.search(r"^(?:static )?\w+\nPs4Sdma" + name + r"\(.*?^\}",
                         sdma_source, re.M | re.S).group() + "\n"
fixture += "#undef Ps4SdmaEmitFenceLocked\n#undef Ps4SdmaCommitRingLocked\n"
fixture += re.search(r"^#define PS4_PROBE_VM_CONTROL_MASK .*?^#define PS4_PROBE_VM_ISOLATION_MASK [^\n]+\n[^\n]+\n",
                     source, re.M | re.S).group()
fixture += "\n".join(re.findall(r"^#define (?:mmGARLIC_FLUSH_REQ|GARLIC_FLUSH_REQ__FLUSH_REQ_MASK|"
                                r"PS4_GMC7_MC_ADDR_LIMIT)\b.*$",
                                source, re.M)) + "\n"
for name in ("Ps4VmStartReg", "Ps4VmEndReg", "Ps4Gmc7VmFlushRegisters", "Ps4Gmc7FlushProbeTables",
             "Ps4Gmc7CheckProbeVmState", "Ps4Gmc7ProbeVmRegistersMatch",
             "Ps4Gmc7ConfirmGartForGfxReset", "Ps4Gmc7SetIsolationProbeMask",
             "Ps4Gmc7PrepareGartProbe", "Ps4Gmc7RestoreGartProbe",
             "Ps4Gmc7BeginFlatProbe",
             "Ps4Gmc7EndFlatProbe"):
    fixture += re.search(r"^(?:static (?:__inline )?)?\w+\n" + name + r"\(.*?^\}",
                         source, re.M | re.S).group() + "\n"
for name in ("EmitProbeVmFlushLocked", "SubmitIbInternal"):
    fixture += re.search(r"^static \w+\nPs4Sdma" + name + r"\(.*?^\}",
                         sdma_source, re.M | re.S).group() + "\n"
fixture += "#define Ps4SdmaSubmitIbInternal SubmitModelIb\n"
for name in ("SelfTest", "WaitProbeCopy", "ProbeCopyMc", "ProbeCopyIb", "ProbeGpuVa"):
    fixture += re.search(r"^(?:static )?\w+\nPs4Sdma" + name + r"\(.*?^\}",
                         sdma_source, re.M | re.S).group() + "\n"
fixture += "#undef Ps4SdmaSubmitIbInternal\n"
fixture += r"""
static unsigned StartupStep, StartupFailure;
static NTSTATUS StartupSelfTest(PPS4_SDMA_STATE sdma)
{
    assert(sdma->Engine[0].Ready && (StartupStep == 0 || StartupStep == 6));
    return ++StartupStep == 1 || StartupFailure == 7 ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}
static NTSTATUS StartupStop(PPS4_SDMA_STATE sdma, ULONG instance)
{
    assert(instance == 0);
    assert(StartupStep == 1 || StartupStep == 7);
    ++StartupStep;
    sdma->Engine[0].Ready = FALSE;
    return StartupFailure == 2 ? STATUS_DEVICE_NOT_READY : STATUS_SUCCESS;
}
static NTSTATUS StartupDrain(PPS4_SDMA_STATE sdma)
{
    assert(StartupStep == 2 && !sdma->Engine[0].Ready);
    return ++StartupStep == StartupFailure ? STATUS_DEVICE_BUSY : STATUS_SUCCESS;
}
static NTSTATUS StartupConfirm(PPS4_GMC7_STATE gmc)
{
    assert(StartupStep == 3 && gmc);
    return ++StartupStep == StartupFailure ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
}
static void StartupShutdown(PPS4_SDMA_STATE sdma)
{
    assert(StartupStep == 4 && !sdma->Engine[0].Ready);
    ++StartupStep;
    sdma->Gmc = NULL;
}
static NTSTATUS StartupInit(PPS4_SDMA_STATE sdma, PPS4_GMC7_STATE gmc)
{
    assert(StartupStep == 5 && !sdma->Gmc && gmc);
    ++StartupStep;
    sdma->Gmc = gmc;
    sdma->Engine[0].Ready = TRUE;
    return STATUS_SUCCESS;
}
#define Ps4SdmaSelfTest StartupSelfTest
#define Ps4SdmaStopStartupQueue StartupStop
#define Ps4SdmaCheckDrained StartupDrain
#define Ps4Gmc7ConfirmGartTlb StartupConfirm
#define Ps4SdmaShutdown StartupShutdown
#define Ps4SdmaInit StartupInit
"""
fixture += re.search(r"^NTSTATUS\nPs4SdmaRunStartupSelfTest\(.*?^\}",
                     sdma_source, re.M | re.S).group() + "\n"
fixture += r"""
#undef Ps4SdmaSelfTest
#undef Ps4SdmaStopStartupQueue
#undef Ps4SdmaCheckDrained
#undef Ps4Gmc7ConfirmGartTlb
#undef Ps4SdmaShutdown
#undef Ps4SdmaInit
static void TestSdmaStartupRetry(void)
{
    const unsigned cases[] = {0, 2, 3, 4, 7};
    PS4_GMC7_STATE gmc = {.PciDeviceId = 0x9923};

    for (unsigned trial = 0; trial < sizeof(cases) / sizeof(cases[0]); ++trial)
    {
        PS4_SDMA_STATE sdma = {.Gmc = &gmc, .Engine = {{.Ready = TRUE}}};
        StartupStep = 0;
        StartupFailure = cases[trial];
        assert(Ps4SdmaRunStartupSelfTest(&sdma) == (trial ? STATUS_IO_TIMEOUT : STATUS_SUCCESS));
        assert(StartupStep == (!trial ? 7 : StartupFailure == 7 ? 8 : StartupFailure));
        assert(sdma.Engine[0].Ready == !trial && sdma.Gmc == &gmc);
    }
}
"""
fixture += re.search(r"^typedef enum _PS4_WDDM_GPUVA_STAGE.*?^} PS4_WDDM_GPUVA_STAGE;",
                     platform, re.M | re.S).group() + "\n"
fixture += r"""
static ULONG ProbeRecoveryStep, ProbeRecoveryFailAt;
static NTSTATUS ProbeGfxDrained(PPS4_GFX7_STATE gfx)
{
    if (CheckIsolation && gfx->Initialized)
        return Ps4Gfx7CheckDrained(gfx);
    if (CheckMaskedIsolation && !gfx->Gmc->Vms[1].Active)
        return STATUS_SUCCESS;
    if (!CheckIsolation && (!gfx->Gmc || gfx->Gmc->WddmVmProbeGart.Size == 0))
        return Ps4Gfx7CheckDrained(gfx);
    assert(gfx && ProbeRecoveryStep == 0);
    return ++ProbeRecoveryStep == ProbeRecoveryFailAt ? STATUS_DEVICE_BUSY : STATUS_SUCCESS;
}
static NTSTATUS ProbeRecoverFence(PPS4_SDMA_STATE sdma, ULONG engine, ULONGLONG fence,
                                  PBOOLEAN cancelled)
{
    assert(engine == 0 && fence == sdma->FailPass && ProbeRecoveryStep == 1);
    assert(sdma->Gmc->Vms[1].Active && (sdma->Gmc->Vms[2].Active || sdma->Gmc->WddmVmProbeGart.Size));
    *cancelled = ++ProbeRecoveryStep != ProbeRecoveryFailAt;
    return *cancelled ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}
static NTSTATUS ProbeSdmaDrained(PPS4_SDMA_STATE sdma)
{
    if (sdma->Submits == 0 || (CheckMaskedIsolation && sdma->Submits == 1))
        return STATUS_SUCCESS;
    assert(sdma->Submits == sdma->FailPass && ProbeRecoveryStep == 2);
    assert(sdma->Gmc->Vms[1].Active && (sdma->Gmc->Vms[2].Active || sdma->Gmc->WddmVmProbeGart.Size));
    return ++ProbeRecoveryStep == ProbeRecoveryFailAt ? STATUS_DEVICE_BUSY : STATUS_SUCCESS;
}
#define Ps4Gfx7CheckDrained ProbeGfxDrained
#define Ps4SdmaRecoverVidMmFence ProbeRecoverFence
#define Ps4SdmaCheckDrained ProbeSdmaDrained
"""
for name in ("QuarantineStartupDma", "RecordWddmGpuVaStage", "RetireWddmGpuVaSdma",
             "WddmGpuVaLostInterrupts", "ProbeGartVmid", "PrepareProbePageTables", "ProbeWddmPageTables",
             "CanPublishVramAfterGpuVaProbe"):
    fixture += re.search(r"^static \w+\nPs4Gpu" + name + r"\(.*?^\}",
                         platform, re.M | re.S).group() + "\n"
fixture += "#undef Ps4Gfx7CheckDrained\n#undef Ps4SdmaRecoverVidMmFence\n#undef Ps4SdmaCheckDrained\n"
fixture += re.search(r"^NTSTATUS\nSoftGpuPlatformSubmitCommand\(.*?^\}",
                     platform, re.M | re.S).group() + "\n"
for name in ("PS4GPU_ESCAPE_HEADER", "PS4GPU_ESCAPE_QUERY_GART"):
    fixture += re.search(r"^typedef struct _" + name + r"\n.*?^} " + name + r", \*\w+;",
                         uapi, re.M | re.S).group() + "\n"
fixture += "#define max(a, b) ((a) > (b) ? (a) : (b))\n"
for name in ("Ps4GartBitTest", "Ps4GartBitSet", "Ps4GartAllocPagesLocked", "Ps4Gmc7QueryGart"):
    body = re.search(r"^(?:static (?:__inline )?)?(?:BOOLEAN|VOID|NTSTATUS)\n" + name +
                     r"\(.*?^\}", source, re.M | re.S).group()
    fixture += body.replace("Ps4GartAllocPagesLocked(", "AllocateRealGartPages(") + "\n"
fixture += r"""
static void TestGartForGfxReset(void)
{
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .MmioBase = RootPfns, .MmioLength = sizeof(RootPfns),
        .GartMcBase = 0x100000, .GartSize = 8 * PAGE_SIZE,
        .GartPtAlloc = {.Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .GpuMcAddr = 0x300000}};
    ULONG requests = TlbRequests;

    RootPfns[0] = (ULONG)(gmc.GartPtAlloc.GpuMcAddr >> PAGE_SHIFT);
    ProbeVmRegisters[Ps4VmStartReg(0)] = (ULONG)(gmc.GartMcBase >> PAGE_SHIFT);
    ProbeVmRegisters[Ps4VmEndReg(0)] = (ULONG)((gmc.GartMcBase + gmc.GartSize - 1) >> PAGE_SHIFT);
    ProbeVmRegisters[mmVM_CONTEXT0_CNTL] = VM_CONTEXT_CNTL__ENABLE_CONTEXT_MASK;
    ExpectedInvalidateMask = 1;

    ++RootPfns[0];
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_DEVICE_CONFIGURATION_ERROR && TlbRequests == requests);
    --RootPfns[0];
    gmc.Vms[1].RootQuarantined = TRUE;
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_DEVICE_BUSY && TlbRequests == requests);
    gmc.Vms[1].RootQuarantined = FALSE;
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_SUCCESS && TlbRequests == requests + 1);

    gmc.Vms[1].VmId = 1;
    gmc.Vms[1].Active = TRUE;
    gmc.Vms[1].PageDir.Domain = PS4_GPU_ALLOC_DOMAIN_VRAM;
    gmc.Vms[1].PageDir.Size = PAGE_SIZE;
    gmc.Vms[1].PageDir.GpuMcAddr = 0x400000;
    RootPfns[1] = (ULONG)(gmc.Vms[1].PageDir.GpuMcAddr >> PAGE_SHIFT);
    ExpectedInvalidateMask = 3;
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_SUCCESS && TlbRequests == requests + 2);
    ++RootPfns[1];
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_DEVICE_BUSY && TlbRequests == requests + 2);
    --RootPfns[1];
    RtlZeroMemory(&gmc.Vms[1], sizeof(gmc.Vms[1]));
    ExpectedInvalidateMask = 1;

    InvalidateFails = TRUE;
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_IO_TIMEOUT && TlbRequests == requests + 3);
    assert(!gmc.AllocLock && gmc.GartMdlInvalidationFailed);
    InvalidateFails = FALSE;
    assert(Ps4Gmc7ConfirmGartForGfxReset(&gmc) == STATUS_DEVICE_NOT_READY &&
           TlbRequests == requests + 3 && !gmc.AllocLock && gmc.GartMdlInvalidationFailed);
    ExpectedInvalidateMask = TlbResponse = 0;
    RootPfns[0] = ProbeVmRegisters[Ps4VmStartReg(0)] = ProbeVmRegisters[Ps4VmEndReg(0)] = 0;
    ProbeVmRegisters[mmVM_CONTEXT0_CNTL] = 0;
}

static void TestGfxResetProbe(void)
{
    {
        ULONG wb[PS4_GMC7_WB_SLOTS] = {0};
        PS4_GMC7_STATE gmc = {.MmioBase = GfxRegisters,
            .MmioLength = sizeof(GfxRegisters), .WbVa = wb};
        PS4_GFX7_STATE gfx = {.Gmc = &gmc,
            .GfxRing = {.FenceWbSlot = 1, .NextFence = 11,
                        .WptrDwords = 0x400}};

        memset(GfxRegisters, 0, sizeof(GfxRegisters));
        GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] =
            gfx.GfxRing.WptrDwords;
        GfxRegisters[mmCP_MEC_CNTL] = CP_MEC_CNTL_HALT_ALL;
        wb[gfx.GfxRing.FenceWbSlot] = 9;
        AdvanceWbReads = 2;
        AdvanceWbSlot = gfx.GfxRing.FenceWbSlot;
        AdvanceWbValue = 11;
        assert(Ps4Gfx7ConfirmRearmFence(&gfx, 10) == STATUS_SUCCESS);
        assert(AdvanceWbReads == 0 && wb[gfx.GfxRing.FenceWbSlot] == 11);

        wb[gfx.GfxRing.FenceWbSlot] = 12;
        assert(Ps4Gfx7ConfirmRearmFence(&gfx, 10) == STATUS_IO_DEVICE_ERROR);
        AdvanceWbReads = 0;
    }

    static const struct
    {
        ULONG DropReg, DropValue, Hub, RearmFault, GartFault;
        NTSTATUS Expected;
        ULONG Edges, Rearms, LoseStallAt;
    } trials[] = {
        {0, 0, 0x100, 0, 0, STATUS_SUCCESS, 4, 1, 0}, /* display traffic */
        {mmCP_ME_CNTL, CP_ME_CNTL_HALT_ALL, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 0, 0, 0},
        {mmGRBM_SOFT_RESET, GRBM_SOFT_RESET_GFX_CP, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 0, 0, 0},
        {mmSRBM_SOFT_RESET, 2, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 3, 0, 0},
        {0, 0, 1UL << 26, 0, 0, STATUS_IO_TIMEOUT, 4, 0, 0},
        {0, 0, MAXULONG, 0, 0, STATUS_DEVICE_NOT_READY, 4, 0, 0},
        {0, 0, 0, 0, 2, STATUS_DEVICE_CONFIGURATION_ERROR, 4, 0, 0},
        {0, 0, 0, 1, 0, STATUS_IO_DEVICE_ERROR, 4, 1, 0},
        {0, 0, 0, 2, 0, STATUS_IO_TIMEOUT, 4, 1, 0},
        {0, 0, 0, 3, 0, STATUS_IO_DEVICE_ERROR, 4, 1, 0},
        {0, 0, 0, 4, 0, STATUS_IO_DEVICE_ERROR, 4, 1, 0},
        {0, 0, 0, 5, 0, STATUS_IO_DEVICE_ERROR, 4, 0, 0},
        {mmRLC_PG_CNTL, 0x2, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 0, 0, 0},
        {mmRLC_CGTT_MGCG_OVERRIDE, MAXULONG, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 0, 0, 0},
        {mmRLC_CGTT_MGCG_OVERRIDE, 0xfffffffc, 0, 0, 0, STATUS_IO_DEVICE_ERROR, 0, 0, 0},
    };
    const ULONGLONG previous = MAXULONG;

    for (ULONG i = 0; i < sizeof(trials) / sizeof(trials[0]); ++i)
    {
        ULONG wb[4] = {0, (ULONG)previous}, backing = 0xaabbccdd;
        PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3, .MmioBase = GfxRegisters,
            .MmioLength = sizeof(GfxRegisters), .WbVa = wb};
        PS4_GFX7_STATE gfx = {.Gmc = &gmc, .Initialized = TRUE, .RlcReady = TRUE, .CpReady = TRUE,
            .MecReady = TRUE, .ComputeQueuePublished = TRUE, .Config = {1, 1},
            .ComputeRing = {.Ready = TRUE, .FenceWbSlot = 3, .RingAlloc = {.GpuMcAddr = 0xf40001000ULL}},
            .GfxRing = {.Ready = TRUE, .RingVa = &backing, .RingAlloc = {.CpuVa = &backing},
                        .RptrWbSlot = 2, .FenceWbSlot = 1, .FenceWbGpuAddr = 4,
                        .WptrDwords = 0x100, .NextFence = previous, .CompletedFence = previous}};

        memset(GfxRegisters, 0, sizeof(GfxRegisters));
        GfxRegisters[mmGMCON_DEBUG] = 0x40;
        GfxRegisters[mmSRBM_SOFT_RESET] = 2;
        GfxRegisters[mmRLC_CNTL] = RLC_CNTL_ENABLE_F32;
        GfxRegisters[mmRLC_PG_CNTL] = 0x8 | 0x2; /* Slim static per-CU PG plus independent source. */
        GfxRegisters[mmRLC_CGTT_MGCG_OVERRIDE] = 0xfffffffc; /* Liverpool golden register value. */
        GfxRegisters[mmCP_RB0_WPTR] = GfxRegisters[mmCP_RB0_RPTR] = gfx.GfxRing.WptrDwords;
        GfxQueueBase[1] = gfx.ComputeRing.RingAlloc.GpuMcAddr;
        GfxActive[1] = 1;
        GfxBank = 0;
        GfxSelectorEcho = TRUE;
        GfxDequeues = 0;
        GfxResetEdges = GfxGartChecks = GfxRearmAttempts = 0;
        DropGfxResetReg = trials[i].DropReg;
        DropGfxResetValue = trials[i].DropValue;
        LoseGfxStallAt = trials[i].LoseStallAt;
        HubAfterGfxReset = trials[i].Hub;
        GfxRearmFault = trials[i].RearmFault;
        DropGfxRehalt = GfxRearmFault == 5;
        FailGfxGartCheck = trials[i].GartFault;

        if (i == 0)
        {
            gfx.ComputeQueuePublished = gfx.ComputeRing.Ready = FALSE;
            assert(Ps4Gfx7ProbeResetDrainedRing(&gfx) == STATUS_DEVICE_NOT_READY);
            assert(!GfxGartChecks && !GfxResetEdges && !GfxDequeues && gfx.GfxRing.Ready);
            gfx.ComputeQueuePublished = gfx.ComputeRing.Ready = TRUE;
            ++gfx.GfxRing.NextFence;
            assert(Ps4Gfx7ProbeResetDrainedRing(&gfx) == STATUS_DEVICE_BUSY);
            assert(!GfxGartChecks && !GfxResetEdges && !gfx.ResetQuarantined && gfx.GfxRing.Ready);
            --gfx.GfxRing.NextFence;
        }

        assert(Ps4Gfx7ProbeResetDrainedRing(&gfx) == trials[i].Expected);
        assert(GfxResetEdges == trials[i].Edges && GfxRearmAttempts == trials[i].Rearms);
        assert(LoseGfxStallAt == 0);
        assert(GfxRegisters[mmRLC_PG_CNTL] == (trials[i].DropReg == mmRLC_PG_CNTL ? 0xa : 0x2));
        assert(GfxDequeues == 1 && !gfx.ComputeQueuePublished && !gfx.ComputeRing.Ready && GfxBank == 0);
        assert(GfxRegisters[mmGMCON_DEBUG] == 0x40);
        assert(GfxRegisters[mmGRBM_SOFT_RESET] == 0);
        assert((GfxRegisters[mmSRBM_SOFT_RESET] & ~SRBM_SOFT_RESET_GRBM_SEM) == 2);
        assert(backing == 0xaabbccdd && gfx.GfxRing.RingAlloc.CpuVa == &backing &&
               gfx.GfxRing.FenceWbSlot == 1 && gfx.GfxRing.RptrWbSlot == 2);
        if (trials[i].Expected == STATUS_SUCCESS)
        {
            assert(!gfx.ResetQuarantined && gfx.CpReady && gfx.RlcReady && !gfx.MecReady);
            assert(wb[1] == 0 && gfx.GfxRing.NextFence == previous + 1 &&
                   Ps4Gfx7QueryCompletedFence(&gfx, FALSE) == previous + 1);
            assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS);
        }
        else
        {
            assert(gfx.ResetQuarantined && !gfx.GfxRing.Ready && !gfx.CpReady);
            assert(Ps4Gfx7QueryCompletedFence(&gfx, FALSE) == previous);
            assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
            assert(Ps4Gfx7ProbeResetDrainedRing(&gfx) == STATUS_DEVICE_NOT_READY);
            assert(GfxResetEdges == trials[i].Edges && GfxRearmAttempts == trials[i].Rearms);
        }
    }
    memset(GfxRegisters, 0, sizeof(GfxRegisters));
    DropGfxResetReg = DropGfxResetValue = HubAfterGfxReset = 0;
    DropGfxRehalt = FALSE;
    GfxQueueBase[1] = GfxSelectorEcho = GfxDequeues = 0;
}

static void TestGfxDrain(void)
{
    ULONG wb[PS4_GMC7_WB_SLOTS] = {0};
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3,
        .MmioBase = GfxRegisters, .MmioLength = sizeof(GfxRegisters), .WbVa = wb};
    PS4_GFX7_STATE gfx = {.Initialized = TRUE, .ComputeQueuePublished = TRUE, .Gmc = &gmc,
        .GfxRing = {.Ready = TRUE, .WptrDwords = 0x100, .CompletedFence = 6, .NextFence = 6},
        .ComputeRing = {.Ready = TRUE, .WptrDwords = 0x200, .FenceWbSlot = 1, .CompletedFence = 2, .NextFence = 2,
                        .RingAlloc.GpuMcAddr = 0xf40032000ULL}};
    GfxQueueBase[1] = gfx.ComputeRing.RingAlloc.GpuMcAddr;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = gfx.GfxRing.WptrDwords;
    GfxRegisters[mmCP_HQD_PQ_RPTR] = GfxRegisters[mmCP_HQD_PQ_WPTR] = gfx.ComputeRing.WptrDwords;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS && GfxBank == 0);

    ++GfxRegisters[mmCP_RB0_WPTR];
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && GfxBank == 0);
    GfxRegisters[mmCP_RB0_WPTR] = MAXULONG;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
    GfxRegisters[mmCP_RB0_WPTR] = gfx.GfxRing.WptrDwords;
    ++GfxRegisters[mmCP_HQD_PQ_WPTR];
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && GfxBank == 0);
    GfxRegisters[mmCP_HQD_PQ_WPTR] = MAXULONG;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY && GfxBank == 0);
    GfxRegisters[mmCP_HQD_PQ_WPTR] = gfx.ComputeRing.WptrDwords;

    const ULONG busy[] = {0x80, 0x100, 0x400000};
    for (unsigned i = 0; i < sizeof(busy) / sizeof(busy[0]); ++i)
    {
        GfxRegisters[mmCP_STAT] = busy[i];
        assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY);
    }
    GfxRegisters[mmCP_STAT] = MAXULONG;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
    GfxRegisters[mmCP_STAT] = 0;

    GfxRegisters[mmGRBM_STATUS] = GRBM_STATUS_CP_BUSY;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY);
    GfxRegisters[mmGRBM_STATUS] = 0;

    const ULONG hubBusy[] = {1, 2, 1UL << 26, 1UL << 27};
    for (unsigned i = 0; i < sizeof(hubBusy) / sizeof(hubBusy[0]); ++i)
    {
        GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = hubBusy[i];
        assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY);
    }
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = MAXULONG;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 0x100; /* Display read does not belong to GFX. */
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS);
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 0;

    /* Consuming the packets is not proof that the expected fence was written. */
    ++gfx.GfxRing.NextFence;
    wb[0] = (ULONG)gfx.GfxRing.NextFence + 1;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && gfx.GfxRing.CompletedFence == 6);
    wb[0] = (ULONG)gfx.GfxRing.NextFence;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS);

    gfx.GfxRing.CompletedFence = MAXULONG;
    gfx.GfxRing.NextFence = (ULONGLONG)MAXULONG + 1;
    wb[0] = 1;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && gfx.GfxRing.CompletedFence == MAXULONG);
    wb[0] = 0;
    gmc.WbVa = NULL;
    assert(Ps4Gfx7QueryCompletedFence(&gfx, FALSE) == MAXULONG);
    gmc.WbVa = wb;
    gfx.GfxRing.FenceWbSlot = PS4_GMC7_WB_SLOTS;
    assert(Ps4Gfx7QueryCompletedFence(&gfx, FALSE) == MAXULONG);
    gfx.GfxRing.FenceWbSlot = 0;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS);

    --gfx.ComputeRing.CompletedFence;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && GfxBank == 0);
    ++gfx.ComputeRing.CompletedFence;
    --GfxRegisters[mmCP_HQD_PQ_RPTR];
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_BUSY && GfxBank == 0);
    ++GfxRegisters[mmCP_HQD_PQ_RPTR];

    BlockGfxSelect = TRUE;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY && GfxBank == 0);
    BlockGfxSelect = FALSE;
    GfxQueueBase[1] += PAGE_SIZE;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY && GfxBank == 0);
    GfxQueueBase[1] = gfx.ComputeRing.RingAlloc.GpuMcAddr;
    BlockGfxRestore = TRUE;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY && GfxBank == 1);
    BlockGfxRestore = FALSE;
    GfxBank = 0;

    gmc.PciDeviceId = 0x9924;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY && GfxBank == 0);
    GfxSelectorEcho = TRUE;
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_SUCCESS && GfxBank == 0);
}

static void TestMecQueueOwnership(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3,
        .MmioBase = GfxRegisters, .MmioLength = sizeof(GfxRegisters)};
    PS4_GFX7_STATE gfx = {.Initialized = TRUE, .Gmc = &gmc,
        .ComputeRing = {.RingAlloc.GpuMcAddr = 0xf40032000ULL}};
    PS4_GFX7_COMPUTE_BANK bank;
    GfxSelectorEcho = FALSE;
    GfxQueueBase[0] = GfxQueueBase[1] = 0;
    GfxActive[1] = 1;
    assert(Ps4Gfx7PrepareComputeQueue(&gfx, &bank) == STATUS_DEVICE_NOT_READY);
    assert(!gfx.ComputeQueuePublished && GfxBank == 0 && !GfxDequeues);

    GfxQueueBase[1] = 0xf40001000ULL;
    BlockGfxDequeue = TRUE;
    assert(Ps4Gfx7PrepareComputeQueue(&gfx, &bank) == STATUS_IO_TIMEOUT);
    assert(!gfx.ComputeQueuePublished && gfx.InheritedComputeUnconfirmed);
    assert(GfxQueueBase[1] == 0xf40001000ULL && GfxBank == 0);
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && GfxDequeues == 1);
    BlockGfxDequeue = FALSE;
    GfxQueueBase[1] = GfxActive[1] = 0;

    assert(Ps4Gfx7PrepareComputeQueue(&gfx, &bank) == STATUS_SUCCESS);
    assert(gfx.ComputeQueuePublished && !gfx.InheritedComputeUnconfirmed && GfxBank == 1 && GfxQueueBase[0] == 0);
    assert(Ps4Gfx7RestoreComputeBank(&gmc, &bank));
    gfx.ComputeRing.Ready = TRUE;
    GfxActive[1] = 1;
    GfxPoll[1] = CP_PQ_WPTR_POLL_CNTL_EN;
    GfxDoorbell[1] = CP_HQD_PQ_DOORBELL_CONTROL_EN;
    GfxDequeues = 0;

    BlockGfxSelect = TRUE;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY);
    assert(gfx.ComputeQueuePublished && !gfx.ComputeRing.Ready && !GfxDequeues && GfxBank == 0);
    assert(Ps4Gfx7CheckDrained(&gfx) == STATUS_DEVICE_NOT_READY);
    BlockGfxSelect = FALSE;
    GfxQueueBase[1] += PAGE_SIZE;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && !GfxDequeues);
    GfxQueueBase[1] = gfx.ComputeRing.RingAlloc.GpuMcAddr;

    BlockGfxPollDisable = TRUE;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && !GfxDequeues);
    BlockGfxPollDisable = FALSE;
    BlockGfxDoorbellDisable = TRUE;
    GfxDoorbell[1] = CP_HQD_PQ_DOORBELL_CONTROL_EN;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && !GfxDequeues);
    BlockGfxDoorbellDisable = FALSE;
    BlockGfxDequeue = TRUE;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_IO_TIMEOUT && GfxDequeues == 1);
    assert(gfx.ComputeQueuePublished && GfxActive[1] == 1 && GfxBank == 0);
    BlockGfxDequeue = FALSE;
    BlockGfxRestore = TRUE;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && !GfxActive[1]);
    assert(gfx.ComputeQueuePublished && GfxBank == 1);
    BlockGfxRestore = FALSE;
    GfxBank = 0;
    GfxRegisters[mmCP_STAT] = CP_STAT_DMA_PENDING;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_IO_TIMEOUT && gfx.ComputeQueuePublished);
    GfxRegisters[mmCP_STAT] = 0;
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 1UL << 26;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_IO_TIMEOUT && gfx.ComputeQueuePublished);
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = MAXULONG;
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_DEVICE_NOT_READY && gfx.ComputeQueuePublished);
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 1UL << 8; /* display traffic */
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_SUCCESS && !gfx.ComputeQueuePublished);
    assert(GfxDequeues == 2 && !GfxActive[1] && !GfxPoll[1] && !GfxDoorbell[1] && GfxBank == 0);
    assert(Ps4Gfx7StopComputeQueue(&gfx) == STATUS_SUCCESS && GfxDequeues == 2);
    GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 0;

    /* Slim's selector can read zero when a write was dropped. Do not activate
     * a newly written base unless restoring the original bank proves it. */
    BlockGfxSelect = TRUE;
    assert(Ps4Gfx7PrepareComputeQueue(&gfx, &bank) == STATUS_DEVICE_NOT_READY);
    assert(gfx.ComputeQueuePublished && GfxBank == 0 && !GfxActive[0] && !GfxActive[1]);
    BlockGfxSelect = FALSE;
    GfxQueueBase[0] = GfxQueueBase[1] = 0;
}

static void TestSmokeDoesNotReuseUnretiredBuffers(void)
{
    ULONG wb[PS4_GMC7_WB_SLOTS] = {0};
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3,
        .MmioBase = GfxRegisters, .MmioLength = sizeof(GfxRegisters), .WbVa = wb};
    for (unsigned phase = 0; phase < 11; ++phase)
    {
        PS4_GFX7_STATE gfx = {.Initialized = TRUE, .ComputeQueuePublished = TRUE, .Gmc = &gmc,
            .GfxRing.Ready = TRUE, .ComputeRing = {.Ready = TRUE, .RingAlloc.GpuMcAddr = 0xf40032000ULL}};
        PS4_GFX3D_STATE gfx3d = {.Initialized = TRUE, .Gmc = &gmc, .Gfx = &gfx,
            .TimeoutDraw = phase == 0, .TimeoutMad = phase == 1 ? 1 : 0, .TimeoutStore = phase == 2,
            .MecMadPasses = phase == 5 || phase >= 8, .WbUnavailable = phase == 6, .RejectStore = phase == 7,
            .FailFreeAt = phase >= 8 ? phase - 7 : 0};
        PS4GPU_ESCAPE_GFX3D_TEST report;
        wb[SMOKE_WB_SLOT] = PS4_GFX3D_STORE_PROBE_WB_VALUE; /* Must not count as the next IB's write. */
        Smoke = &gfx3d;
        GfxRegisters[mmCP_RB0_WPTR] = GfxRegisters[mmCP_RB0_RPTR] = 0;
        GfxRegisters[mmCP_HQD_PQ_WPTR] = GfxRegisters[mmCP_HQD_PQ_RPTR] = 0;
        GfxQueueBase[1] = gfx.ComputeRing.RingAlloc.GpuMcAddr;
        GfxActive[1] = 1;
        NTSTATUS status = Ps4Gfx3dSmokeTest(&gfx3d, phase == 4 ? NULL : &report);
        if (phase == 0)
        {
            assert(status == STATUS_IO_TIMEOUT && gfx3d.SmokeRenderBo.Size && !gfx3d.Frees && !gfx3d.MadCalls);
            assert(gfx3d.Draws == 1 && Ps4Gfx3dSmokeTest(&gfx3d, &report) == STATUS_DEVICE_BUSY);
            Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeRenderBo);
        }
        else if (phase <= 2)
        {
            assert(status == (phase == 1 ? STATUS_IO_TIMEOUT : STATUS_DATA_ERROR));
            assert(gfx3d.SmokeSrcBo.Size && gfx3d.SmokeDstBo.Size && gfx3d.Frees == 1);
            assert(gfx3d.MadCalls == 1 && gfx3d.StoreCalls == (phase == 2));
            assert(Ps4Gfx3dSmokeTest(&gfx3d, &report) == STATUS_DEVICE_BUSY);
            Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeSrcBo);
            Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeDstBo);
        }
        else if (phase < 8)
        {
            assert(status == STATUS_SUCCESS && gfx3d.MadCalls == (phase == 5 ? 1U : 2U) && gfx3d.Frees == 3);
            assert(gfx3d.StoreCalls == (phase != 5 && phase != 6));
            assert(gfx.ComputeQueuePublished == (phase != 4) && gfx.ComputeRing.Ready == (phase != 4));
        }
        else
        {
            assert(status == STATUS_DEVICE_NOT_READY);
            assert(gfx3d.SmokeRenderBo.Size == (phase == 8 ? 64 * 64 * sizeof(ULONG) : 0));
            assert(!!gfx3d.SmokeSrcBo.Size == (phase == 9 || phase == 10));
            assert(!!gfx3d.SmokeDstBo.Size == (phase == 9));
            assert(gfx3d.MadCalls == (phase == 8 ? 0U : 1U));
            assert(Ps4Gfx3dSmokeTest(&gfx3d, &report) == STATUS_DEVICE_BUSY);
            if (gfx3d.SmokeRenderBo.Size)
                Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeRenderBo);
            if (gfx3d.SmokeSrcBo.Size)
                Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeSrcBo);
            if (gfx3d.SmokeDstBo.Size)
                Ps4Gmc7GttFree(&gmc, &gfx3d.SmokeDstBo);
        }
        assert(gfx3d.WbAllocs == (phase == 2 || phase == 3 || phase == 4 || phase == 6 || phase == 7));
        assert(gfx3d.WbFrees == (phase == 3 || phase == 4 || phase == 7));
        assert(gfx3d.WbReads == (phase == 3 || phase == 4));
        assert(gfx3d.WbLive == (phase == 2));
    }
    GfxQueueBase[1] = 0;
    Smoke = NULL;
}

static void TestGfxSelfTestHoldsWriteback(void)
{
    ULONG wb[PS4_GMC7_WB_SLOTS] = {0};
    PS4_GMC7_STATE gmc = {.WbVa = wb};
    PS4_GFX7_STATE gfx = {.Initialized = TRUE, .Gmc = &gmc, .GfxRing = {.Ready = TRUE, .FenceWbSlot = 1}};
    GfxSelfTestFixture = &gfx;

    assert(Ps4Gfx7SelfTest(&gfx) == STATUS_IO_TIMEOUT);
    assert(gfx.SelfTestWritebackHeld && gfx.SelfTestFence == 1 && GfxSelfTestSlotLive);
    assert(!GfxSelfTestFrees && GfxSelfTestAllocs == 1 && GfxSelfTestSubmits == 1);
    assert(Ps4Gfx7SelfTest(&gfx) == STATUS_DEVICE_BUSY && !gfx.SelfTestLock);
    wb[1] = 2; /* A future writeback cannot release the slot. */
    assert(Ps4Gfx7SelfTest(&gfx) == STATUS_DEVICE_BUSY && !GfxSelfTestFrees);
    assert(GfxSelfTestAllocs == 1 && GfxSelfTestSubmits == 1);

    wb[1] = 1;
    FinishGfxSelfTest = TRUE;
    assert(Ps4Gfx7SelfTest(&gfx) == STATUS_SUCCESS && gfx.SelfTestFence == 2);
    assert(gfx.SelfTestSentinel == 0xcafebabe && !gfx.SelfTestWritebackHeld && !GfxSelfTestSlotLive);
    assert(GfxSelfTestFrees == 2 && GfxSelfTestAllocs == 2 && GfxSelfTestSubmits == 2);
    GfxSelfTestFixture = NULL;
}

static void TestSdmaWriteback(void)
{
    ULONG wb = 9;
    PS4_GMC7_STATE gmc = {.WbVa = &wb};
    PS4_SDMA_ENGINE engine = {.NextFence = 8, .LastSubmittedFence = 8, .CompletedFence = 7};

    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 7 && engine.CompletedFence == 7);
    engine.NextFence = 9;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 7);
    wb = 8;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 8);

    engine.CompletedFence = 0xffffffffULL;
    engine.LastSubmittedFence = engine.NextFence = 0x100000000ULL;
    wb = 1;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 0xffffffffULL);
    wb = 0;
    gmc.WbVa = NULL;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 0xffffffffULL);
    gmc.WbVa = &wb;
    engine.FenceWbSlot = PS4_GMC7_WB_SLOTS;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 0xffffffffULL);
    engine.FenceWbSlot = 0;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 0x100000000ULL);
    wb = 0xffffffffU;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, &engine) == 0x100000000ULL);
}

static void TestSdmaProbeRingFlush(void)
{
    PS4_GMC7_STATE gmc = {.PciDeviceId = 0x9923};
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc, .Engine = {{.Ready = TRUE}}};
    PPS4_SDMA_ENGINE eng = &sdma.Engine[0];
    ULONGLONG fence = 0;
    const ULONG vmid = 9;
    static ULONG ring[PS4_SDMA_RING_SIZE_BYTES / sizeof(ULONG)];
    const ULONG start = RTL_NUMBER_OF(ring) - 1;
    eng->RingVa = ring;
    gmc.Vms[vmid].Active = TRUE;
    gmc.Vms[vmid].PageDir.GpuMcAddr = NATIVE_TABLE_MC;
    eng->WptrBytes = start * sizeof(ULONG);
    assert(Ps4SdmaSubmitIbInternal(&sdma, PAGE_SIZE, 8, 0, TRUE, &fence) == STATUS_INVALID_PARAMETER);
    RingReserveFails = TRUE;
    assert(Ps4SdmaSubmitIbInternal(&sdma, PAGE_SIZE, 8, vmid, TRUE, &fence) == STATUS_DEVICE_NOT_READY);
    assert(!fence && !ring[start] && !ring[0] && !RingCommits &&
           eng->WptrBytes == start * sizeof(ULONG));
    RingReserveFails = FALSE;
    assert(Ps4SdmaSubmitIbInternal(&sdma, PAGE_SIZE, 8, vmid, TRUE, &fence) == STATUS_SUCCESS);
    assert(fence == 1 && RingCommits == 1);
    const ULONG prefix[] = {
        0xf000000e, 16 + vmid, NATIVE_TABLE_MC >> PAGE_SHIFT,
        0xf000000e, mmVM_INVALIDATE_REQUEST, 1U << vmid,
        8, mmVM_INVALIDATE_REQUEST * 4, 0, 0, 0, 0x0fff000a
    };
    for (ULONG word = 0; word < RTL_NUMBER_OF(prefix); ++word)
        assert(ring[(start + word) % RTL_NUMBER_OF(ring)] == prefix[word]);
    assert(ring[11] == 0 && ring[12] == ((vmid << 16) | 4) && ring[13] == PAGE_SIZE);
    assert(ring[14] == 0 && ring[15] == 8 && ring[16] == MAXULONG && ReservedDwords == 21);

    eng->WptrBytes = 0;
    assert(Ps4SdmaSubmitIbInternal(&sdma, PAGE_SIZE, 8, 0, FALSE, &fence) == STATUS_SUCCESS);
    assert(ReservedDwords == 12 && ring[0] == 0 && ring[4] == 4 && RingCommits == 2);
}

static void TestSdmaStartupStop(ULONG instance)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = 0x9923, .MmioBase = SdmaRegisters,
                          .MmioLength = sizeof(SdmaRegisters), .WbVa = SdmaRegisters};
    const ULONGLONG pending = 3, completed = 2;
    const ULONG offset = instance ? 0x200 : 0;
    const ULONG otherReset = instance ? 0x100000 : 0x40;
    static ULONG ring[PS4_SDMA_RING_DWORDS];
    for (ULONG trial = 0; trial < 4; ++trial)
    {
        PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc,
            .Engine = {{.Ready = TRUE, .NextFence = 1, .CompletedFence = 1, .LastSubmittedFence = 1},
                       {.Ready = TRUE, .Instance = 1, .NextFence = 1, .CompletedFence = 1,
                        .LastSubmittedFence = 1}}};
        PPS4_SDMA_ENGINE eng = &sdma.Engine[instance];
        eng->RingVa = ring;
        eng->LastSubmittedFence = eng->NextFence = pending;
        eng->CompletedFence = completed;
        memset(SdmaRegisters, 0, sizeof(SdmaRegisters));
        SdmaResetEdges = 0;
        DropSdmaResetEdge = trial < 2 ? 0 : trial - 1;
        ExpectedSdmaResetMask = instance ? 0x40 : 0x100000;
        SdmaRegisters[0x398] = otherReset;
        SdmaRegisters[0x3480 + offset] = SdmaRegisters[0x348a + offset] = 1;
        SdmaRegisters[0x340d] = SdmaRegisters[0x360d] = 0x82001;
        if (trial == 1)
            SdmaRegisters[0x340d + offset] &= ~0x2000U;
        const NTSTATUS status = Ps4SdmaStopStartupQueue(&sdma, instance);
        assert(!eng->Ready && sdma.Engine[1 - instance].Ready && sdma.Initialized);
        assert(eng->NextFence == pending && eng->CompletedFence == completed);
        assert(eng->StartupQueueStopped == (trial == 0));
        assert((SdmaRegisters[0x398] & otherReset) != 0);
        if (trial == 0)
        {
            assert(status == STATUS_SUCCESS && SdmaResetEdges == 2 && SdmaRegisters[0x398] == otherReset);
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
            SdmaRegisters[0x393] = instance ? 1 : 4;
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
        }
        else
        {
            assert(status == (trial == 1 ? STATUS_IO_TIMEOUT : STATUS_DEVICE_NOT_READY));
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_NOT_READY);
        }
    }
}

static void TestSdmaDrainWaitsForMemory(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .MmioBase = SdmaRegisters,
                          .MmioLength = sizeof(SdmaRegisters), .WbVa = SdmaRegisters};
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc,
        .Engine = {{.Ready = TRUE, .NextFence = 1, .CompletedFence = 1, .LastSubmittedFence = 1},
                   {.Ready = TRUE, .Instance = 1, .NextFence = 1, .CompletedFence = 1,
                    .LastSubmittedFence = 1}}};

    memset(SdmaRegisters, 0, sizeof(SdmaRegisters));
    SdmaRegisters[0x340d] = SdmaRegisters[0x360d] = 0x82001;
    assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
    SdmaRegisters[0x340d] = 0x02001; /* Pending MC read with RPTR and fence both caught up. */
    assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
    SdmaRegisters[0x340d] = 0x82001;
    SdmaRegisters[0x360d] = 0x80001; /* Pending MC write on SDMA1. */
    assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
    SdmaRegisters[0x360d] = 0x82001;
    for (ULONG pending = 1; pending <= 4; pending <<= 2)
    {
        SdmaRegisters[0x393] = pending;
        assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
    }
    SdmaRegisters[0x393] = 0;
    assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
}

static void TestSdmaDrainChecksPublishedPointer(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .MmioBase = SdmaRegisters,
                          .MmioLength = sizeof(SdmaRegisters), .WbVa = SdmaRegisters};
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc,
        .Engine = {{.Ready = TRUE, .NextFence = 1, .CompletedFence = 1, .LastSubmittedFence = 1},
                   {.Ready = TRUE, .Instance = 1, .NextFence = 1, .CompletedFence = 1,
                    .LastSubmittedFence = 1}}};

    memset(SdmaRegisters, 0, sizeof(SdmaRegisters));
    SdmaRegisters[0x340d] = SdmaRegisters[0x360d] = 0x82001;
    for (ULONG instance = 0; instance < RTL_NUMBER_OF(sdma.Engine); ++instance)
    {
        ULONG *regs = SdmaRegisters + instance * 0x200;
        sdma.Engine[instance].WptrBytes = regs[PS4_REG_SDMA0_GFX_RB_RPTR] = 16;
        regs[PS4_REG_SDMA0_GFX_RB_WPTR] = 20;
        assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
        regs[PS4_REG_SDMA0_GFX_RB_WPTR] = PS4_SDMA_RING_SIZE_BYTES | 16;
        assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
        regs[PS4_REG_SDMA0_GFX_RB_WPTR] = MAXULONG;
        assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_NOT_READY);
        regs[PS4_REG_SDMA0_GFX_RB_WPTR] = 16;
        assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
    }
}

static void TestSdmaRecoverVidMmFence(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = 0x9923, .MmioBase = SdmaRegisters,
                          .MmioLength = sizeof(SdmaRegisters), .WbVa = SdmaRegisters,
                          .WddmVramReserve.Size = PAGE_SIZE};
    static ULONG ring[PS4_SDMA_RING_DWORDS];
    PS4_SDMA_ENGINE initial = {.Instance = 1, .Ready = TRUE, .RingVa = ring, .WptrBytes = 16, .RptrWbSlot = 1,
        .NextFence = 8, .LastSubmittedFence = 8, .PreviousSubmittedFence = 6, .CompletedFence = 6,
        .Firmware.Payload = (const UCHAR *)"firmware"};
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc,
        .Engine = {{.Ready = TRUE, .NextFence = 100, .CompletedFence = 100, .LastSubmittedFence = 100}}};
    PPS4_SDMA_ENGINE eng = &sdma.Engine[1];
    ULONG *regs = SdmaRegisters + 0x200;
    BOOLEAN cancelled;

    memset(SdmaRegisters, 0, sizeof(SdmaRegisters));
    SdmaRegisters[0x340d] = SdmaRegisters[0x360d] = 0x82001;
    SdmaResetEdges = DropSdmaResetEdge = 0;
    ExpectedSdmaResetMask = 0x40;
    SdmaRegisters[PS4_REG_SDMA0_GFX_RB_CNTL] = PS4_SDMA_RB_CNTL_RB_ENABLE;
    SdmaRegisters[PS4_REG_SDMA0_CNTL] = PS4_SDMA_CNTL_TRAP_ENABLE;
    *eng = initial;
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, 7, &cancelled) == STATUS_DEVICE_BUSY);
    eng->CompletedFence = 5;
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, 8, &cancelled) == STATUS_DEVICE_BUSY);
    eng->CompletedFence = 6;
    sdma.Engine[0].LastSubmittedFence = 101;
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, 8, &cancelled) == STATUS_DEVICE_BUSY);
    assert(eng->Ready && !SdmaResetEdges && !cancelled);
    sdma.Engine[0].LastSubmittedFence = 100;
    SdmaRegisters[PS4_REG_SDMA0_GFX_RB_WPTR] = 16;
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, 8, &cancelled) == STATUS_DEVICE_BUSY);
    assert(eng->Ready && !SdmaResetEdges && !cancelled);
    SdmaRegisters[PS4_REG_SDMA0_GFX_RB_WPTR] = 0;

    for (unsigned trial = 0; trial < 5; ++trial)
    {
        const BOOLEAN withheld = trial == 4;
        const ULONGLONG fence = withheld ? 9 : 8;
        *eng = initial;
        if (withheld)
            eng->NextFence = eng->VidMmWithheldFence = fence;
        ring[0] = MAXULONG;
        SdmaResetEdges = RuntimeRearms = 0;
        DropSdmaResetEdge = trial == 0 ? 2 : 0;
        RuntimeGartStatus = trial == 1 ? STATUS_DEVICE_HARDWARE_ERROR : STATUS_SUCCESS;
        RuntimeLateFence = trial == 3 ? 8 : 0;
        SdmaRegisters[eng->FenceWbSlot] = 6;
        SdmaRegisters[0x398] = 0;
        const ULONG trap = trial == 2 ? PS4_SDMA_CNTL_TRAP_ENABLE : 0;
        regs[PS4_REG_SDMA0_CNTL] = trap;
        const NTSTATUS status = Ps4SdmaRecoverVidMmFence(&sdma, 1, fence, &cancelled);
        assert(eng->NextFence == fence && !eng->StartupQueueStopped);
        assert(sdma.Engine[0].Ready && sdma.Engine[0].CompletedFence == 100);
        assert(SdmaRegisters[PS4_REG_SDMA0_GFX_RB_CNTL] == PS4_SDMA_RB_CNTL_RB_ENABLE &&
               SdmaRegisters[PS4_REG_SDMA0_CNTL] == PS4_SDMA_CNTL_TRAP_ENABLE);
        if (trial < 2)
        {
            assert(status != STATUS_SUCCESS && !eng->Ready && !cancelled);
            assert(!RuntimeRearms && ring[0] == MAXULONG && eng->CompletedFence == 6);
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_NOT_READY);
        }
        else
        {
            assert(status == STATUS_SUCCESS && eng->Ready && RuntimeRearms == 1);
            assert(cancelled == (trial != 3) && eng->CompletedFence == (trial == 3 ? 8 : 6));
            assert(!eng->VidMmWithheldFence);
            assert((regs[PS4_REG_SDMA0_CNTL] & PS4_SDMA_CNTL_TRAP_ENABLE) == trap);
            SdmaRegisters[eng->FenceWbSlot] = (ULONG)fence;
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
            ++eng->NextFence;
            eng->WptrBytes = 16;
            RuntimeCommitRingLocked(&gmc, eng);
            assert(eng->LastSubmittedFence == fence + 1 && eng->PreviousSubmittedFence == eng->CompletedFence);
            assert(regs[PS4_REG_SDMA0_GFX_RB_WPTR] == 16 && SdmaRegisters[PS4_REG_SDMA0_GFX_RB_WPTR] == 0);
            regs[PS4_REG_SDMA0_GFX_RB_RPTR] = 16;
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY);
            assert(eng->CompletedFence == (trial == 3 ? 8 : 6));
            SdmaRegisters[eng->FenceWbSlot] = (ULONG)fence + 1;
            assert(Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
        }
    }
}

static void TestSdmaPartialVidMmCopy(void)
{
    PS4_GMC7_STATE gmc = {.Initialized = TRUE, .PciDeviceId = 0x9923, .MmioBase = SdmaRegisters,
                          .MmioLength = sizeof(SdmaRegisters), .WbVa = SdmaRegisters,
                          .WddmVramReserve.Size = PAGE_SIZE};
    static ULONG ring[PS4_SDMA_RING_DWORDS];
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Gmc = &gmc,
        .Engine = {{.Ready = TRUE},
                   {.Instance = 1, .Ready = TRUE, .RingVa = ring, .RptrWbSlot = 1,
                    .NextFence = 8, .LastSubmittedFence = 6, .CompletedFence = 6,
                    .CancelledThroughFence = 8, .Firmware.Payload = (const UCHAR *)"firmware"}}};
    PPS4_SDMA_ENGINE eng = &sdma.Engine[1];
    ULONG *regs = SdmaRegisters + 0x200;
    const ULONGLONG src = 0xf40001000ULL, dst = 0xf50002000ULL;
    const ULONG bytes = 3 * 1024 * 1024;
    ULONGLONG fence = 0;
    BOOLEAN cancelled;

    memset(SdmaRegisters, 0, sizeof(SdmaRegisters));
    memset(ring, 0, sizeof(ring));
    SdmaResetEdges = DropSdmaResetEdge = RuntimeRearms = RuntimeLateFence = 0;
    RuntimeGartStatus = STATUS_SUCCESS;
    ExpectedSdmaResetMask = 0x40;
    SdmaRegisters[eng->FenceWbSlot] = 6;
    SdmaRegisters[0x340d] = SdmaRegisters[0x360d] = 0x82001;
    regs[PS4_REG_SDMA0_GFX_RB_CNTL] = PS4_SDMA_RB_CNTL_RB_ENABLE;
    regs[PS4_REG_SDMA0_GFX_IB_CNTL] = PS4_SDMA_IB_CNTL_IB_ENABLE;

    regs[PS4_REG_SDMA0_STATUS_REG] &= ~0x2000U;
    assert(Ps4SdmaCopyLinearOnEngine(&sdma, 1, dst, src, bytes, Ps4SdmaVidMmAfterPrefix, &fence) ==
           STATUS_DEVICE_BUSY && !fence && eng->NextFence == 8);
    regs[PS4_REG_SDMA0_STATUS_REG] = 0x82001;
    assert(Ps4SdmaCopyLinearOnEngine(&sdma, 1, dst, src, bytes, Ps4SdmaVidMmAfterPrefix, &fence) ==
           STATUS_SUCCESS && fence == 10 && eng->VidMmWithheldFence == fence);
    assert(eng->PreviousSubmittedFence == 6 && eng->LastSubmittedFence == 9 && eng->NextFence == 10);
    assert(regs[PS4_REG_SDMA0_GFX_RB_WPTR] == 11 * sizeof(ULONG) && regs[PS4_REG_SDMA0_F32_CNTL] == 0);
    assert(ring[0] == PS4_SDMA_OPCODE_COPY && ring[1] == PAGE_SIZE && ring[2] == 0);
    assert(ring[3] == (ULONG)src && ring[4] == src >> 32 && ring[5] == (ULONG)dst && ring[6] == dst >> 32);
    assert(ring[7] == PS4_SDMA_OPCODE_FENCE && ring[8] == 0x12340000 && ring[9] == 0xf && ring[10] == 9);

    regs[PS4_REG_SDMA0_GFX_RB_RPTR] = regs[PS4_REG_SDMA0_GFX_RB_WPTR];
    SdmaRegisters[eng->FenceWbSlot] = 10;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, eng) == 6);
    SdmaRegisters[eng->FenceWbSlot] = 9;
    assert(Ps4SdmaCheckDrained(&sdma) == STATUS_DEVICE_BUSY && eng->CompletedFence == 6);
    assert(Ps4SdmaUpdateCompletedFence(&gmc, eng) == 9);
    assert(Ps4SdmaCopyLinearOnEngine(&sdma, 1, dst, src, bytes, Ps4SdmaVidMmNoProbe, NULL) ==
           STATUS_DEVICE_NOT_READY);
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, 11, &cancelled) == STATUS_DEVICE_BUSY && !SdmaResetEdges);
    assert(Ps4SdmaRecoverVidMmFence(&sdma, 1, fence, &cancelled) == STATUS_SUCCESS && cancelled);
    assert(RuntimeRearms == 1 && !eng->VidMmWithheldFence && eng->CompletedFence == 9 &&
           eng->CancelledThroughFence == 10 && Ps4SdmaCheckDrained(&sdma) == STATUS_SUCCESS);
    assert(Ps4SdmaCopyLinearOnEngine(&sdma, 1, dst, src, bytes, Ps4SdmaVidMmNoProbe, &fence) ==
           STATUS_SUCCESS && fence == 11);
    assert(ring[0] == PS4_SDMA_OPCODE_COPY && ring[7] == PS4_SDMA_OPCODE_COPY &&
           ring[1] + ring[8] == bytes && ring[14] == PS4_SDMA_OPCODE_FENCE && ring[17] == 11);
    SdmaRegisters[eng->FenceWbSlot] = 10;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, eng) == 9);
    SdmaRegisters[eng->FenceWbSlot] = 11;
    assert(Ps4SdmaUpdateCompletedFence(&gmc, eng) == 11);
}

static void TestSdmaSelfTestLifetime(void)
{
    PS4_GMC7_STATE gmc = {.GartReady = TRUE, .WddmVramReserve.Size = PAGE_SIZE};
    PS4_SDMA_STATE sdma = {.Initialized = TRUE, .Engine = {{.Ready = TRUE}}, .Gmc = &gmc};
    ULONG *vram, *result;

    ProbeRunning = TRUE;
    FailSelfTestCopy = TRUE;
    assert(Ps4SdmaSelfTest(&sdma) == STATUS_DEVICE_BUSY);
    assert(SelfTestAborts == 1 && SelfTestCommits == 0 && sdma.SelfTestFence == 0);
    FailSelfTestCopy = FALSE;
    HoldSelfTestFence = TRUE;
    assert(Ps4SdmaSelfTest(&sdma) == STATUS_IO_TIMEOUT);
    assert(SelfTestCommits == 1 && sdma.SelfTestFence == 1);
    vram = gmc.SdmaSelfTestVram.CpuVa;
    result = gmc.SdmaSelfTestResult.CpuVa;
    assert(vram && result && !sdma.SelfTestLock);
    assert(Ps4SdmaSelfTest(&sdma) == STATUS_IO_TIMEOUT && SelfTestCommits == 1);
    assert(*vram == PS4_SDMA_SELFTEST_PATTERN && *result == PS4_SDMA_SELFTEST_PATTERN);

    sdma.Completed = sdma.SelfTestFence;
    HoldSelfTestFence = FALSE;
    gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4SdmaSelfTest(&sdma) == STATUS_DEVICE_NOT_READY && SelfTestCommits == 1);
    gmc.GartMdlInvalidationFailed = FALSE;
    assert(Ps4SdmaSelfTest(&sdma) == STATUS_SUCCESS && SelfTestCommits == 2);
    assert(sdma.SelfTestVerifyWord == PS4_SDMA_SELFTEST_PATTERN);
    assert(vram == gmc.SdmaSelfTestVram.CpuVa && result == gmc.SdmaSelfTestResult.CpuVa);
    Ps4Gmc7VramFree(&gmc, &gmc.SdmaSelfTestVram);
    Ps4Gmc7GttFree(&gmc, &gmc.SdmaSelfTestResult);
    ProbeRunning = FALSE;
}

static void TestSdmaGpuVaProbe(void)
{
    PS4_GMC7_STATE gmc = {.GartReady = 1, .MmioBase = &gmc, .MmioLength = 4096,
                          .WddmVramReserve.Size = PAGE_SIZE, .UvdAliasVmidReserved = 1,
                          .IdleVmPageDir = {.Domain = 1, .Size = 2 * PAGE_SIZE, .GpuMcAddr = 0xf00100000ULL}};
    typeof(*((PPS4_SDMA_STATE)0)) sdma = {.Initialized = 1, .Gmc = &gmc};
    ProbeRunning = 1;
    assert(Ps4SdmaProbeGpuVa(&sdma) == STATUS_SUCCESS && sdma.Submits == 3);
    assert(sdma.Vm[0] != sdma.Vm[1] && sdma.Vm[2] == sdma.Vm[0]);
    assert(RootPfns[sdma.Vm[0]] == gmc.IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(RootPfns[sdma.Vm[1]] == gmc.IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(!gmc.SdmaVmProbeVram.Size && !gmc.SdmaVmProbeResult.Size);

    sdma.Submits = 0;
    sdma.Corrupt = 1;
    assert(Ps4SdmaProbeGpuVa(&sdma) == STATUS_DATA_ERROR && sdma.Submits == 1);
    assert(!gmc.SdmaVmProbeVram.Size && !gmc.SdmaVmProbeResult.Size);

    sdma.Submits = 0;
    sdma.Corrupt = 0;
    sdma.FailPass = 2;
    assert(Ps4SdmaProbeGpuVa(&sdma) == STATUS_IO_TIMEOUT && sdma.Submits == 2);
    assert(!gmc.Vms[sdma.Vm[0]].Active);
    assert(gmc.Vms[sdma.Vm[1]].Active && gmc.Vms[sdma.Vm[1]].RootQuarantined);
    assert(gmc.SdmaVmProbeVram.CpuVa && gmc.SdmaVmProbeResult.CpuVa);
    assert(Ps4SdmaProbeGpuVa(&sdma) == STATUS_DEVICE_BUSY && sdma.Submits == 2);
    gmc.GartReady = 0; /* Engine and MMU stop boundary. */
    assert(Ps4Gmc7VmDestroy(&gmc, sdma.Vm[1]) == STATUS_SUCCESS);
    Ps4Gmc7GttFree(&gmc, &gmc.SdmaVmProbeResult);
    Ps4Gmc7VramFree(&gmc, &gmc.SdmaVmProbeVram);
    ProbeRunning = 0;
}

static void TestGpuVmMap(PPS4_GMC7_STATE gmc)
{
    ULONGLONG dir[2] = {0}, otherDir[2] = {0}, table[512] = {0}, other[512] = {0};
    ULONGLONG start = 511 * PAGE_SIZE;
    PS4_GPU_ALLOC tables[PS4_GPUVM_PDE_COUNT] = {{.CpuVa = table}};
    PS4_GPU_ALLOC otherTables[2] = {{.CpuVa = other}};
    PS4_GPU_ALLOC backing = {.Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .CpuVa = Noncontiguous,
                             .Size = 2 * PAGE_SIZE};
    IgnoreAcknowledge = 0;
    InvalidateFails = 0;
    gmc->Vms[1] = (PS4_GPU_VM){.Active = 1, .PageDir.CpuVa = dir, .PageTables = tables};
    gmc->Vms[2] = (PS4_GPU_VM){.Active = 1, .PageDir.CpuVa = otherDir, .PageTables = otherTables};
    table[511] = 0x91027;
    other[511] = 0x72061;

    LastPhysical = 1ULL << 40;
    assert(Ps4Gmc7VmMap(gmc, 1, start, &backing, 0, backing.Size, PS4GPU_VM_FLAG_READABLE) ==
           STATUS_INVALID_ADDRESS);
    assert(table[511] == 0x91027 && dir[1] == 0);

    LastPhysical = 0x57000;
    FailVramAlloc = 1;
    assert(Ps4Gmc7VmMap(gmc, 1, start, &backing, 0, backing.Size, PS4GPU_VM_FLAG_READABLE) ==
           STATUS_INSUFFICIENT_RESOURCES);
    assert(table[511] == 0x91027 && dir[1] == 0);

    FailVramAlloc = 0;
    memset(NewTable, 0xff, sizeof(NewTable));
    assert(Ps4Gmc7VmMap(gmc, 1, start, &backing, 0, backing.Size, PS4GPU_VM_FLAG_READABLE) ==
           STATUS_SUCCESS);
    assert(dir[1] == 0xf00030001ULL && table[511] == 0x31027 && NewTable[0] == 0x57027);
    assert(NewTable[1] == 0 && table[510] == 0 && other[511] == 0x72061);

    backing.Domain = PS4_GPU_ALLOC_DOMAIN_VRAM;
    backing.GpuMcAddr = 0xf00050000ULL;
    backing.CpuPhys = 0xfffffff000ULL;
    assert(Ps4Gmc7VmMap(gmc, 1, start, &backing, 0, backing.Size, PS4GPU_VM_FLAG_WRITEABLE) ==
           STATUS_INVALID_ADDRESS);
    assert(Ps4Gmc7VmMap(gmc, 1, start, &backing, 0, PAGE_SIZE, PS4GPU_VM_FLAG_WRITEABLE) ==
           STATUS_SUCCESS);
    assert(table[511] == 0xfffffff041ULL && other[511] == 0x72061);
    assert(Ps4Gmc7VmUnmapAlloc(gmc, 1, &backing) == STATUS_SUCCESS);
    assert(table[511] == 0 && NewTable[0] == 0x57027 && other[511] == 0x72061);
    assert(Ps4Gmc7VmUnmap(gmc, 1, start + PAGE_SIZE, PAGE_SIZE) == STATUS_SUCCESS);
    assert(table[511] == 0 && NewTable[0] == 0 && other[511] == 0x72061);
}

static void TestGpuVmRoot(void)
{
    const ULONGLONG idleBase = 0xf00020000ULL;
    ULONG vmid = 0, next = 0;
    typeof(*((PPS4_GMC7_STATE)0)) gmc = {
        .Initialized = 1, .GartReady = 1, .MmioBase = RootPfns, .MmioLength = 4096,
        .IdleVmPageDir = {.Size = 8192, .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .GpuMcAddr = idleBase}
    };
    PS4_GPU_ALLOC backing = {.Size = PAGE_SIZE, .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM,
                             .GpuMcAddr = 0xf00070000ULL, .CpuPhys = 0x100070000ULL};

    assert(Ps4Gmc7VmCreate(&gmc, &vmid) == STATUS_SUCCESS && vmid == 1);
    assert(RootPfns[vmid] == gmc.Vms[vmid].PageDir.GpuMcAddr >> PAGE_SHIFT);
    gmc.Vms[vmid].InFlightSubmits = 1;
    assert(Ps4Gmc7VmDestroy(&gmc, vmid) == STATUS_DEVICE_BUSY && VramFrees == 0);
    gmc.Vms[vmid].InFlightSubmits = 0;
    assert(Ps4Gmc7VmDestroy(&gmc, vmid) == STATUS_SUCCESS && VramFrees == 1);
    assert(RootPfns[vmid] == idleBase >> PAGE_SHIFT && !gmc.Vms[vmid].Active);

    assert(Ps4Gmc7VmCreate(&gmc, &vmid) == STATUS_SUCCESS && vmid == 1);
    assert(Ps4Gmc7VmMap(&gmc, vmid, PAGE_SIZE, &backing, 0, PAGE_SIZE, PS4GPU_VM_FLAG_READABLE) ==
           STATUS_SUCCESS);
    InvalidateFails = 1;
    assert(Ps4Gmc7VmUnmapAlloc(&gmc, vmid, &backing) == STATUS_IO_TIMEOUT);
    assert(gmc.Vms[vmid].RootQuarantined && gmc.Vms[vmid].PageTables && VramFrees == 1);
    assert(Ps4Gmc7VmDestroy(&gmc, vmid) == STATUS_DEVICE_NOT_READY);
    InvalidateFails = 0;
    assert(Ps4Gmc7VmCreate(&gmc, &next) == STATUS_SUCCESS && next == 2);

    InvalidateFails = 1;
    assert(Ps4Gmc7VmDestroy(&gmc, next) == STATUS_IO_TIMEOUT && VramFrees == 1);
    assert(gmc.Vms[next].RootQuarantined && RootPfns[next] == idleBase >> PAGE_SHIFT);
    assert(Ps4Gmc7VmCreate(&gmc, &next) == STATUS_IO_TIMEOUT && next == 0);
    assert(gmc.Vms[3].RootQuarantined && !gmc.Vms[3].Active);
    gmc.GartReady = 0;
    for (vmid = 1; vmid <= 3; ++vmid)
        assert(Ps4Gmc7VmDestroy(&gmc, vmid) == STATUS_SUCCESS);
    assert(VramFrees == 5);
}

static void TestGpuVmRetirement(void)
{
    ULONG vmid;
    unsigned frees = VramFrees;
    typeof(*((PPS4_HW_STATE)0)) hw = {
        .Initialized = 1,
        .Gmc = {
            .Initialized = 1, .GartReady = 1, .MmioBase = RootPfns, .MmioLength = 4096,
            .IdleVmPageDir = {.Size = 8192, .Domain = PS4_GPU_ALLOC_DOMAIN_VRAM,
                              .GpuMcAddr = 0xf00020000ULL}
        }
    };
    PS4_GPU_VM *vm;

    InvalidateFails = 0;
    assert(Ps4Gmc7VmCreate(&hw.Gmc, &vmid) == STATUS_SUCCESS && vmid == 1);
    vm = &hw.Gmc.Vms[vmid];
    vm->OwnerPid = &hw;
    hw.Bos[0].MappedVmMask = 1 << vmid;
    vm->InFlightSubmits = 1;
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, NULL, FALSE) == STATUS_DEVICE_BUSY);
    assert(hw.BoLock == 0 && vm->Active && !vm->MutationPending && VramFrees == frees);

    vm->InFlightSubmits = 0;
    vm->LastGfxFence = hw.Gfx.GfxRing.CompletedFence = 42;
    vm->LastComputeFence = hw.Gfx.ComputeRing.CompletedFence = 21;
    vm->LastSdmaFence = 9;
    hw.Sdma.Completed = 8;
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, NULL, FALSE) == STATUS_IO_TIMEOUT);
    assert(vm->Active && !vm->MutationPending && !vm->RootQuarantined);
    assert(VramFrees == frees && hw.Bos[0].MappedVmMask == 1U << vmid);
    hw.Sdma.Completed = 9;
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, NULL, FALSE) == STATUS_SUCCESS);
    assert(!vm->Active && VramFrees == frees + 1 && hw.Bos[0].MappedVmMask == 0);

    assert(Ps4Gmc7VmCreate(&hw.Gmc, &vmid) == STATUS_SUCCESS && vmid == 1);
    vm->OwnerPid = &hw;
    vm->OwnerDevice = &vmid;
    vm->LastSdmaFence = 10;
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, &vm, TRUE) == STATUS_ACCESS_DENIED);
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, &vmid, TRUE) == STATUS_IO_TIMEOUT);
    assert(vm->Active && !vm->OwnerPid && !vm->OwnerDevice && VramFrees == frees + 1);
    hw.Sdma.Completed = 10;
    assert(Ps4HwDestroyVmInternal(&hw, vmid, &hw, &vmid, FALSE) == STATUS_ACCESS_DENIED);
    hw.Gmc.GartReady = 0;
    assert(Ps4Gmc7VmDestroy(&hw.Gmc, vmid) == STATUS_SUCCESS);
}

static void TestWddmNativePageTable(void)
{
    PS4GPU_CONTEXT context = {.Hw.Gmc = {
        .GartReady = 1,
        .WddmVramReserve = {.CpuPhys = NATIVE_TABLE_CPU_PHYS, .GpuMcAddr = NATIVE_TABLE_MC,
                            .Size = 8 * PAGE_SIZE}
    }};
    SOFTGPU_DEVICE device = {
        .PlatformContext = &context,
        .LocalMemory = NativeTable, .LocalMemorySize = 8 * PAGE_SIZE,
        .FrameBufferPhys.QuadPart = 0x12000000, .FrameBufferSize = 2 * PAGE_SIZE
    };
    SOFTGPU_PROCESS process = {.Magic = SOFTGPU_PROCESS_MAGIC, .Adapter = &device};
    SOFTGPU_PROCESS otherProcess = {.Magic = SOFTGPU_PROCESS_MAGIC, .Adapter = &device};
    SOFTGPU_CONTEXT binding = {.Process = &process};
    DXGKARG_SETROOTPAGETABLE set = {.Address.SegmentId = 2, .NumEntries = 512};
    DXGKARG_GETROOTPAGETABLESIZE geometry = {.NumberOfPte = 512};
    DXGK_PTE ptes[2] = {{.Valid = 1, .ReadOnly = 1, .CacheCoherent = 1, .PageAddress = 0x73},
                       {.Valid = 1, .Segment = 2, .PageAddress = 3}};
    DXGK_PTE zero = {0};
    ULONGLONG *leaf = NativeTable + 4 * 512;
    DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE update = {
        .PageTableAddress.CpuVirtual = leaf, .pPageTableEntries = ptes,
        .StartIndex = 510, .NumPageTableEntries = 2, .FirstPteVirtualAddress = 1022 * PAGE_SIZE,
        .UpdateMode = DXGK_PAGETABLEUPDATE_CPU_VIRTUAL
    };
    ULONGLONG rootCpu = 0;
    unsigned flushes = Flushes;
    leaf[510] = leaf[511] = leaf[512] = 0xabcd;

    assert(SoftGpuPlatformGetRootPageTableSize(&geometry) == 2 * PAGE_SIZE);
    assert(geometry.NumberOfPte == 512);
    geometry.NumberOfPte++;
    assert(SoftGpuPlatformGetRootPageTableSize(&geometry) == 0);
    assert(geometry.NumberOfPte == 513);

    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_HANDLE);
    update.hProcess = &process;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    assert(leaf[510] == 0xabcd && Flushes == flushes);
    process.PagingProcess = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_DEVICE_STATE);
    DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE initLeaf = update;
    initLeaf.StartIndex = 0;
    initLeaf.NumPageTableEntries = 512;
    initLeaf.FirstPteVirtualAddress = 512 * PAGE_SIZE;
    initLeaf.Flags.InitialUpdate = initLeaf.Flags.Repeat = 1;
    initLeaf.pPageTableEntries = &zero;
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_SUCCESS);
    flushes++;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    assert(leaf[510] == 0x73027 && leaf[511] == (NATIVE_TABLE_CPU_PHYS + 0x3061));
    assert(leaf[512] == 0xabcd && Flushes == flushes + 1);

    ptes[0].ReadOnly = 0;
    ptes[1].Segment = 0;
    ptes[1].PageAddress = 1ULL << (40 - PAGE_SHIFT);
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    assert(leaf[510] == 0x73027 && leaf[511] == (NATIVE_TABLE_CPU_PHYS + 0x3061));
    update.NumPageTableEntries = 3;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_PARAMETER);
    update.NumPageTableEntries = 2;
    update.FirstPteVirtualAddress -= PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_PARAMETER);
    update.FirstPteVirtualAddress += PAGE_SIZE;
    ptes[1].Zero = 1;
    ptes[1].PageAddress = 0;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    assert(leaf[511] == 0);
    ptes[1].Zero = 0;
    ptes[1].NoExecute = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_NOT_SUPPORTED);
    assert(Flushes == flushes + 2);

    DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE physicalLeaf = initLeaf;
    physicalLeaf.UpdateMode = DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
    physicalLeaf.PageTableAddress.GpuPhysical =
        (D3DGPU_PHYSICAL_ADDRESS){.SegmentId = 2, .SegmentOffset = 4 * PAGE_SIZE};
    assert(SoftGpuPlatformUpdatePageTable(&device, &physicalLeaf) == STATUS_SUCCESS);

    ptes[0] = (DXGK_PTE){.Valid = 1, .Segment = 2, .PageTableAddress = 3};
    update.PageTableAddress.CpuVirtual = NativeTable;
    update.PageTableLevel = 1;
    update.StartIndex = 511;
    update.NumPageTableEntries = 1;
    update.FirstPteVirtualAddress = (ULONGLONG)511 * 512 * PAGE_SIZE;
    BreakSecondTablePage = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    BreakSecondTablePage = 0;
    TableOutsideVram = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    TableOutsideVram = 0;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_DEVICE_STATE);
    assert(!process.NativeRootMcAddress && !binding.NativeRootMcAddress);
    assert(SoftGpuPlatformSetRootPageTable(&device, &binding, &set, &rootCpu) == STATUS_SUCCESS);
    assert(process.NativeRootMcAddress == NATIVE_TABLE_MC);
    assert(binding.NativeRootMcAddress == NATIVE_TABLE_MC);
    assert(rootCpu == NATIVE_TABLE_CPU_PHYS);

    ptes[0] = (DXGK_PTE){0};
    update.UpdateMode = DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
    update.PageTableAddress.GpuPhysical =
        (D3DGPU_PHYSICAL_ADDRESS){.SegmentId = 2, .SegmentOffset = 0};
    update.StartIndex = 0;
    update.NumPageTableEntries = 512;
    update.FirstPteVirtualAddress = 0;
    update.Flags.Repeat = 1;
    update.Flags.InitialUpdate = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    for (unsigned idx = 0; idx < 1024; ++idx)
        assert(NativeTable[idx] == (idx == 1 ?
               NATIVE_TABLE_MC + 4 * PAGE_SIZE + PS4_GMC7_VM_PTE_VALID : 0));
    assert(NativeTable[1] == NATIVE_TABLE_MC + 4 * PAGE_SIZE + PS4_GMC7_VM_PTE_VALID);
    assert(SoftGpuPlatformSetRootPageTable(&device, &binding, &set, &rootCpu) == STATUS_SUCCESS);
    assert(binding.NativeRootMcAddress == NATIVE_TABLE_MC);
    assert(rootCpu == NATIVE_TABLE_CPU_PHYS);
    assert(NativeTable[1] == NATIVE_TABLE_MC + 4 * PAGE_SIZE + PS4_GMC7_VM_PTE_VALID);

    update.UpdateMode = DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
    update.PageTableAddress.GpuPhysical = (D3DGPU_PHYSICAL_ADDRESS){.SegmentId = 2, .SegmentOffset = 6 * PAGE_SIZE};
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    update.hProcess = &otherProcess;
    update.PageTableAddress.GpuPhysical.SegmentOffset = PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    update.PageTableAddress.GpuPhysical.SegmentOffset = 6 * PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    update.Flags.Repeat = 0;
    update.Flags.InitialUpdate = 0;
    update.StartIndex = 511;
    update.NumPageTableEntries = 1;
    update.FirstPteVirtualAddress = (ULONGLONG)511 * 512 * PAGE_SIZE;
    ptes[0] = (DXGK_PTE){.Valid = 1, .Segment = 2, .PageTableAddress = 4};
    flushes = Flushes;
    otherProcess.Adapter = NULL;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_HANDLE);
    assert(NativeTable[6 * 512 + 511] == 0 && Flushes == flushes);
    otherProcess.Adapter = &device;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    ptes[0].PageTableAddress = 7;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    ptes[0].PageTableAddress = 5;
    for (ULONG idx = 5 * 512; idx < 6 * 512; ++idx)
        NativeTable[idx] = 0x73027;
    update.StartIndex--;
    update.FirstPteVirtualAddress -= 512 * PAGE_SIZE;
    update.NumPageTableEntries = 2;
    update.Flags.Repeat = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    assert(NativeTable[6 * 512 + 510] == 0 && NativeTable[6 * 512 + 511] == 0 && Flushes == flushes);
    assert(NativeTable[5 * 512] == 0x73027 && NativeTable[6 * 512 - 1] == 0x73027);
    update.StartIndex++;
    update.FirstPteVirtualAddress += 512 * PAGE_SIZE;
    update.NumPageTableEntries = 1;
    update.Flags.Repeat = 0;
    PendingNativePde = &NativeTable[6 * 512 + 511];
    PendingNativeLeaf = &NativeTable[5 * 512];
    NativeLeafFlushedBeforePublish = FALSE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    assert(NativeLeafFlushedBeforePublish);
    PendingNativePde = PendingNativeLeaf = NULL;
    assert(NativeTable[1023] == 0 && NativeTable[6 * 512 + 511] == NATIVE_TABLE_MC + 0x5001);
    ++flushes; /* Child invalidation is published before its PDE. */
    assert(Flushes == flushes + 1);

    update.PageTableAddress.GpuPhysical.SegmentOffset = 7 * PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_ADDRESS);
    update.PageTableAddress.GpuPhysical.SegmentOffset = 6 * PAGE_SIZE + 8;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_PARAMETER);
    update.PageTableAddress.GpuPhysical.SegmentOffset = 6 * PAGE_SIZE;
    update.PageTableAddress.GpuPhysical.SegmentId = 1;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_INVALID_PARAMETER);
    assert(Flushes == flushes + 1);

    set.Address.SegmentOffset = 6 * PAGE_SIZE;
    assert(SoftGpuPlatformSetRootPageTable(&device, &binding, &set, &rootCpu) == STATUS_INVALID_ADDRESS);
    assert(binding.NativeRootMcAddress == NATIVE_TABLE_MC);
    binding.Process = &otherProcess;
    assert(SoftGpuPlatformSetRootPageTable(&device, &binding, &set, &rootCpu) == STATUS_SUCCESS);
    assert(binding.NativeRootMcAddress == NATIVE_TABLE_MC + 6 * PAGE_SIZE);
    assert(rootCpu == NATIVE_TABLE_CPU_PHYS + 6 * PAGE_SIZE);
    set.NumEntries = 513;
    assert(SoftGpuPlatformSetRootPageTable(&device, &binding, &set, &rootCpu) == STATUS_INVALID_PARAMETER);
    assert(binding.NativeRootMcAddress == NATIVE_TABLE_MC + 6 * PAGE_SIZE);

    initLeaf.UpdateMode = DXGK_PAGETABLEUPDATE_GPU_PHYSICAL;
    initLeaf.PageTableAddress.GpuPhysical = (D3DGPU_PHYSICAL_ADDRESS){.SegmentId = 2, .SegmentOffset = 5 * PAGE_SIZE};
    initLeaf.FirstPteVirtualAddress = (ULONGLONG)511 * 512 * PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_INVALID_ADDRESS);
    initLeaf.hProcess = &otherProcess;
    initLeaf.Flags.InitialUpdate = 0;
    flushes = Flushes;
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_SUCCESS);
    assert(Flushes == flushes + 2);
    for (unsigned idx = 0; idx < 512; ++idx)
        assert(NativeTable[5 * 512 + idx] == 0);
    initLeaf.Flags.InitialUpdate = 1;
    DXGK_PTE validLeaf = {.Valid = 1, .ReadOnly = 1, .CacheCoherent = 1, .PageAddress = 0x76};
    initLeaf.pPageTableEntries = &validLeaf;
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_SUCCESS);
    update.PageTableAddress.GpuPhysical.SegmentId = 2;
    flushes = Flushes;
    assert(SoftGpuPlatformUpdatePageTable(&device, &update) == STATUS_SUCCESS);
    assert(Flushes == flushes + 1 && NativeTable[5 * 512] == 0x76027 &&
           NativeTable[6 * 512 - 1] == 0x76027);
    initLeaf.PageTableAddress.GpuPhysical.SegmentOffset = 4 * PAGE_SIZE;
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_INVALID_ADDRESS);
    {
        ULONGLONG physical = 0;
        BOOLEAN zero = TRUE;
        ULONG level = 9;
        const ULONGLONG mapped =
            (ULONGLONG)511 * PS4_GPUVM_PT_ENTRIES * PAGE_SIZE + 123;

        assert(SoftGpuPlatformWalkGpuVaPage(
            &device, NATIVE_TABLE_CPU_PHYS + 6 * PAGE_SIZE,
            PS4_GPUVM_PT_ENTRIES, mapped, SoftGpuGpuVaRead | SoftGpuGpuVaExecute,
            &physical, &zero, &level));
        assert(physical == 0x76000 + 123 && !zero && level == 0);
        assert(!SoftGpuPlatformWalkGpuVaPage(
            &device, NATIVE_TABLE_CPU_PHYS + 6 * PAGE_SIZE,
            PS4_GPUVM_PT_ENTRIES, mapped, SoftGpuGpuVaWrite,
            &physical, &zero, &level));
    }
    {
        DXGK_BUILDPAGINGBUFFER_FLUSHTLB flush = {
            .StartVirtualAddress = 0,
            .EndVirtualAddress = PS4_GPUVM_WDDM_BYTES
        };
        assert(SoftGpuPlatformFlushTlb(&device, &flush) == STATUS_SUCCESS);
        flush.StartVirtualAddress = flush.EndVirtualAddress + PAGE_SIZE;
        assert(SoftGpuPlatformFlushTlb(&device, &flush) == STATUS_DEVICE_NOT_READY);
        context.Hw.Gmc.GartReady = 0;
        flush.StartVirtualAddress = 0;
        assert(SoftGpuPlatformFlushTlb(&device, &flush) == STATUS_DEVICE_NOT_READY);
        context.Hw.Gmc.GartReady = 1;
    }
    SoftGpuPlatformReleaseProcessPageTables(&device, &process);
    assert(SoftGpuPlatformUpdatePageTable(&device, &initLeaf) == STATUS_SUCCESS);
    assert(NativeTable[6 * 512 + 511] == NATIVE_TABLE_MC + 0x5001);
    SoftGpuPlatformReleaseProcessPageTables(&device, &otherProcess);
    ExFreePoolWithTag(context.NativeTableTracking, PS4GPU_TAG);
}

static void TestWddmGpuVaProbe(void)
{
    PS4GPU_CONTEXT context = {.WddmDma = {.Initialized = TRUE, .Enabled = TRUE}};
    PPS4_GMC7_STATE gmc = &context.Hw.Gmc;
    PPS4_SDMA_STATE sdma = &context.Hw.Sdma;
    SOFTGPU_DEVICE device = {.PlatformContext = &context, .LocalMemory = NativeTable,
                             .LocalMemorySize = sizeof(NativeTable), .PhysicalDeviceObject = &context};
    const DXGKARG_SUBMITCOMMAND submit = {.Fence = 1};
    ULONGLONG baselineTables[3 * PAGE_SIZE / sizeof(ULONGLONG)];
    ULONG vmid, unused;
    unsigned requests, rootWrites;

    gmc->GartReady = 1;
    gmc->MmioBase = RootPfns;
    gmc->MmioLength = sizeof(ProbeVmRegisters);
    gmc->IdleVmPageDir = (PS4_GPU_ALLOC){.Domain = 1, .Size = 2 * PAGE_SIZE, .GpuMcAddr = 0xf00100000ULL};
    gmc->WddmVramReserve = (PS4_VRAM_RESERVATION){.Size = sizeof(NativeTable),
        .CpuPhys = NATIVE_TABLE_CPU_PHYS, .GpuMcAddr = NATIVE_TABLE_MC};
    sdma->Gmc = gmc;
    sdma->Ih = &context.Hw.Ih;
    context.Hw.Ih.Initialized = context.Hw.Ih.Enabled = TRUE;
    ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 3; /* Enabled, two levels, 512 PTEs per table. */
    for (ULONG id = 1; id < PS4_GMC7_MAX_VMIDS; ++id)
    {
        ProbeVmRegisters[Ps4VmEndReg(id)] = PS4_GPUVM_MAX_PFN - 1;
        RootPfns[id] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
    }
    assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC + sizeof(NativeTable) - PAGE_SIZE, 0, FALSE, FALSE, &vmid) ==
           STATUS_INVALID_ADDRESS && vmid == 0);

    requests = TlbRequests;
    rootWrites = RootWrites;
    context.Hw.Ih.Pending.Count = 1;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(sdma->RingFlushes == 0);
    vmid = sdma->Vm[1];
    assert(sdma->Vm[0] == 0 && vmid != 0 && sdma->Vm[2] == vmid);
    assert(TlbRequests == requests + 3 && RootWrites == rootWrites + 2);
    assert(!gmc->Vms[vmid].Active && RootPfns[vmid] == gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(WddmProbeFlushed[0] == 1 && WddmProbeFlushed[1] == 3 &&
           WddmProbeFlushed[2] == Ps4WddmGpuVaFinished && WddmProbeFlushed[3] == STATUS_SUCCESS);

    memcpy(baselineTables, NativeTable, sizeof(baselineTables));
    assert(GarlicFlushes == 0);
    gmc->PciDeviceId = 0x9923;
    sdma->Submits = 0;
    CheckGarlicOrder = TRUE;
    assert(Ps4GpuProbeWddmPageTables(&device, 11) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(GarlicFlushes == 2 && !gmc->Vms[vmid].Active);
    assert(!memcmp(baselineTables, NativeTable, sizeof(baselineTables)));
    CheckGarlicOrder = FALSE;

    sdma->Submits = 0;
    FailGarlicRead = TRUE;
    requests = TlbRequests;
    assert(Ps4GpuProbeWddmPageTables(&device, 11) == STATUS_DEVICE_NOT_CONNECTED && sdma->Submits == 1);
    assert(GarlicFlushes == 3 && TlbRequests == requests && !gmc->Vms[vmid].Active);
    FailGarlicRead = FALSE;
    gmc->PciDeviceId = 0;
    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 11) == STATUS_NOT_SUPPORTED && sdma->Submits == 1);
    assert(GarlicFlushes == 3 && TlbRequests == requests);

    PS4_GFX7_STATE *gfx = &context.Hw.Gfx;
    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 12) == STATUS_DEVICE_NOT_READY && gfx->ProbeSubmits == 0);
    gfx->Gmc = gmc;
    gfx->Initialized = gfx->GfxRing.Ready = TRUE;
    gmc->Initialized = TRUE;
    gmc->MmioLength = sizeof(GfxRegisters);
    gmc->WbVa = GfxRegisters;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = 0;
    gfx->GfxRing.NextFence = 1;
    assert(!Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 12) && gfx->ProbeSubmits == 0);
    assert(WddmProbeFlushed[3] == (ULONG)STATUS_DEVICE_BUSY);
    gfx->GfxRing.CompletedFence = 1;
    rootWrites = RootWrites;
    requests = TlbRequests;
    const ULONG blockedModes[] = {13, 18};
    for (unsigned i = 0; i < sizeof(blockedModes) / sizeof(blockedModes[0]); ++i)
    {
        const ULONG mode = blockedModes[i];
        assert(Ps4GpuCanPublishVramAfterGpuVaProbe(&device, mode));
        assert(gfx->ProbeSubmits == 0 && sdma->Submits == 0 &&
               RootWrites == rootWrites && TlbRequests == requests);
        assert(context.WddmDma.Enabled && !context.StartupDmaQuarantined);
        assert(WddmProbeFlushed[0] == mode && WddmProbeFlushed[1] == 0 &&
               WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
               WddmProbeFlushed[3] == (ULONG)STATUS_NOT_SUPPORTED);
    }
    gfx->ProbeCorrupt = TRUE;
    assert(Ps4GpuProbeWddmPageTables(&device, 13) == STATUS_DATA_ERROR && gfx->ProbeSubmits == 1);
    assert(!gmc->Vms[vmid].Active && !context.StartupDmaQuarantined);
    gfx->ProbeCorrupt = FALSE;
    gfx->ProbeSubmits = 0;
    rootWrites = RootWrites;
    requests = TlbRequests;
    assert(Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 12) && gfx->ProbeSubmits == 1);
    assert(RootWrites == rootWrites && TlbRequests == requests &&
           WddmProbeFlushed[0] == 12 && WddmProbeFlushed[1] == 0);
    gfx->ProbeSubmits = 0;
    ProbeGfxIh = &context.Hw.Ih;
    ProbeGfxOverflowPass = 2;
    assert(Ps4GpuProbeWddmPageTables(&device, 13) == STATUS_DATA_ERROR && gfx->ProbeSubmits == 2);
    assert(WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
           WddmProbeFlushed[3] == (ULONG)STATUS_DATA_ERROR);
    assert(!gmc->Vms[vmid].Active && !context.StartupDmaQuarantined);
    ProbeGfxOverflowPass = 0;
    ProbeGfxIh = NULL;
    gfx->ProbeSubmits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 13) == STATUS_SUCCESS && gfx->ProbeSubmits == 3);
    assert(sdma->Submits == 0 && !gmc->Vms[vmid].Active);
    assert(!memcmp(baselineTables, NativeTable, sizeof(baselineTables)));

    sdma->Submits = 0;
    ExpectedInvalidateMask = 1UL << 8;
    requests = TlbRequests;
    rootWrites = RootWrites;
    assert(Ps4GpuProbeWddmPageTables(&device, 6) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(sdma->Vm[0] == 0 && sdma->Vm[1] == 8 && sdma->Vm[2] == 8 && !sdma->RingFlushes);
    assert(!memcmp(baselineTables, NativeTable, sizeof(baselineTables)));
    assert(TlbRequests == requests + 3 && RootWrites == rootWrites + 2);
    assert(!gmc->Vms[8].Active && RootPfns[8] == gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);

    gmc->Vms[8].Active = TRUE;
    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 6) == STATUS_DEVICE_BUSY && sdma->Submits == 1);
    assert(TlbRequests == requests + 3 && RootWrites == rootWrites + 2);
    assert(gmc->Vms[8].Active && !gmc->Vms[vmid].Active);
    gmc->Vms[8].Active = FALSE;
    ExpectedInvalidateMask = 0;

    sdma->Submits = 0;
    FailProbeCopyFlush = TRUE;
    assert(Ps4GpuProbeWddmPageTables(&device, 2) == STATUS_IO_DEVICE_ERROR && sdma->Submits == 0);
    assert(WddmProbeFlushed[0] == 2 && WddmProbeFlushed[1] == 0 &&
           WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
           WddmProbeFlushed[3] == (ULONG)STATUS_IO_DEVICE_ERROR);
    FailProbeCopyFlush = FALSE;
    sdma->Corrupt = 1;
    requests = TlbRequests;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_DATA_ERROR && sdma->Submits == 1);
    assert(!gmc->Vms[vmid].Active && TlbRequests == requests);
    sdma->Submits = 0;
    sdma->Corrupt = 0;
    sdma->FaultPass = 2;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_DATA_ERROR && sdma->Submits == 2);
    assert(context.Hw.Ih.Fault.Count == 2 && context.Hw.Ih.Fault.Address == PAGE_SIZE &&
           !gmc->Vms[vmid].Active &&
           RootPfns[vmid] == gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(context.WddmDma.Enabled && !context.StartupDmaQuarantined);
    assert(SoftGpuPlatformSubmitCommand(&device, &submit) == STATUS_SUCCESS && WddmDispatches == 1);
    assert(WddmProbeFlushed[1] == 1 && WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
           WddmProbeFlushed[3] == (ULONG)STATUS_DATA_ERROR &&
           WddmProbeFlushed[4] == PAGE_SIZE && WddmProbeFlushed[6] == 0x02077001);

    sdma->Submits = 0;
    sdma->FaultPass = 0;
    context.Hw.Ih.Enabled = FALSE;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_DEVICE_NOT_READY && sdma->Submits == 0);
    context.Hw.Ih.Enabled = TRUE;
    sdma->InvalidateFailureAfterPass = 2;
    requests = TlbRequests;
    rootWrites = RootWrites;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_IO_TIMEOUT && sdma->Submits == 2);
    assert(TlbRequests == requests + 2 && RootWrites == rootWrites + 1);
    assert(RootPfns[vmid] == NATIVE_TABLE_MC >> PAGE_SHIFT);
    assert(gmc->Vms[vmid].Active && gmc->Vms[vmid].RootQuarantined);
    assert(context.StartupDmaQuarantined && !context.WddmDma.Enabled);
    assert(SoftGpuPlatformSubmitCommand(&device, &submit) == STATUS_NOT_SUPPORTED && WddmDispatches == 1);

    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    InvalidateFails = 0;
    sdma->Submits = 0;
    sdma->InvalidateFailureAfterPass = 3;
    requests = TlbRequests;
    rootWrites = RootWrites;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_IO_TIMEOUT && sdma->Submits == 3);
    assert(TlbRequests == requests + 3 && RootWrites == rootWrites + 2);
    assert(gmc->Vms[vmid].Active && gmc->Vms[vmid].RootQuarantined);
    assert(context.StartupDmaQuarantined && !context.WddmDma.Enabled);

    InvalidateFails = 0;
    sdma->Submits = 0;
    sdma->InvalidateFailureAfterPass = 0;
    sdma->FailPass = 2;
    /* Model a fresh adapter start for the timeout case. */
    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    requests = TlbRequests;
    assert(Ps4GpuProbeWddmPageTables(&device, 3) == STATUS_IO_TIMEOUT && sdma->Submits == 2);
    assert(sdma->RingFlushes == 1 && WddmProbeFlushed[0] == 3);
    assert(TlbRequests == requests + 1 && RootPfns[vmid] == NATIVE_TABLE_MC >> PAGE_SHIFT);
    assert(gmc->Vms[vmid].Active && gmc->Vms[vmid].RootQuarantined);
    assert(context.StartupDmaQuarantined && !context.WddmDma.Enabled && context.WddmDma.Initialized);
    assert(SoftGpuPlatformSubmitCommand(&device, &submit) == STATUS_NOT_SUPPORTED && WddmDispatches == 1);
    assert(Ps4Gmc7VmReleaseReservedRoot(gmc, vmid, TRUE) == STATUS_DEVICE_NOT_READY);
    assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC, 0, FALSE, FALSE, &unused) == STATUS_DEVICE_BUSY && unused == 0);
    assert(Ps4Gmc7VmCreate(gmc, &unused) == STATUS_SUCCESS);
    assert(unused != vmid);
    assert(Ps4Gmc7VmDestroy(gmc, unused) == STATUS_SUCCESS);

    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    sdma->Submits = 0;
    sdma->FailPass = 1;
    rootWrites = RootWrites;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_IO_TIMEOUT && sdma->Submits == 1);
    assert(RootWrites == rootWrites && context.StartupDmaQuarantined && !context.WddmDma.Enabled);

    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    sdma->Submits = 0;
    sdma->FailPass = 0;
    InvalidateFails = 1;
    assert(Ps4GpuProbeWddmPageTables(&device, 1) == STATUS_IO_TIMEOUT && sdma->Submits == 1);
    assert(!gmc->Vms[vmid].Active && gmc->Vms[vmid].RootQuarantined);
    assert(gmc->Vms[vmid].PageDir.GpuMcAddr == NATIVE_TABLE_MC);
    assert(context.StartupDmaQuarantined && !context.WddmDma.Enabled);
    assert(Ps4Gmc7VmReleaseReservedRoot(gmc, vmid, TRUE) == STATUS_DEVICE_NOT_READY);
    assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC, 0, FALSE, FALSE, &unused) == STATUS_DEVICE_BUSY && unused == 0);
    InvalidateFails = 0;

    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 2) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(ProbeSystemFetches == 2 && !ProbeSystemIb && !gmc->WddmVmProbeSystemPage);
    assert(!gmc->Vms[vmid].Active && RootPfns[vmid] == gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);

    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 9) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(ProbeSystemLeafLookups == 6 && ProbeSystemFetches == 2);
    assert(!ProbeSystemIb && !gmc->WddmVmProbeSystemPage && !gmc->Vms[1].Active);

    /* A non-idle context blocks the shared depth change before any VM bind. */
    sdma->Submits = 0;
    gmc->Vms[8].Active = TRUE;
    assert(Ps4GpuProbeWddmPageTables(&device, 10) == STATUS_DEVICE_BUSY && sdma->Submits == 1);
    gmc->Vms[8].Active = FALSE;
    assert(ProbeVmRegisters[mmVM_CONTEXT1_CNTL] == 3);

    for (ULONG trial = 0; trial < 3; ++trial)
    {
        sdma->Submits = 0;
        sdma->FailPass = trial == 1 ? 2 : 0;
        sdma->InvalidateFailureAfterPass = trial == 2 ? 3 : 0;
        context.WddmDma.Enabled = TRUE;
        context.StartupDmaQuarantined = FALSE;
        assert(Ps4GpuProbeWddmPageTables(&device, 10) == (trial ? STATUS_IO_TIMEOUT : STATUS_SUCCESS));
        assert(sdma->Submits == (trial == 1 ? 2 : 3));
        assert(context.StartupDmaQuarantined == (trial != 0));
        assert(gmc->Vms[1].RootQuarantined == (trial != 0));
        assert(ProbeVmRegisters[mmVM_CONTEXT1_CNTL] == (trial ? 1 : 3));
        assert(ProbeVmRegisters[Ps4VmEndReg(1)] ==
               (trial ? PS4_GPUVM_PT_ENTRIES : PS4_GPUVM_MAX_PFN) - 1);
        memset(&gmc->Vms[1], 0, sizeof(gmc->Vms[1]));
        RootPfns[1] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
        ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 3;
        ProbeVmRegisters[Ps4VmEndReg(1)] = PS4_GPUVM_MAX_PFN - 1;
        InvalidateFails = 0;
    }
    sdma->InvalidateFailureAfterPass = 0;

    /* Binding, executing and detaching each can leave a system page live. */
    for (unsigned mode = 2; mode <= 9; mode += 7)
    {
        for (unsigned phase = 1; phase <= 3; ++phase)
        {
            memset(gmc->Vms, 0, sizeof(gmc->Vms));
            sdma->Submits = 0;
            InvalidateFails = phase == 1;
            sdma->FailPass = phase == 2 ? 2 : 0;
            sdma->InvalidateFailureAfterPass = phase == 3 ? 3 : 0;
            assert(Ps4GpuProbeWddmPageTables(&device, mode) == STATUS_IO_TIMEOUT && sdma->Submits == phase);
            assert(ProbeSystemIb && gmc->WddmVmProbeSystemPage == ProbeSystemIb);
            assert(gmc->Vms[vmid].RootQuarantined);
            assert(Ps4GpuProbeWddmPageTables(&device, mode) == STATUS_DEVICE_BUSY && sdma->Submits == phase);
            MmFreeContiguousMemorySpecifyCache(gmc->WddmVmProbeSystemPage, PAGE_SIZE, MmCached);
            gmc->WddmVmProbeSystemPage = NULL;
        }
    }

    InvalidateFails = 0;
    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    sdma->InvalidateFailureAfterPass = 0;
    for (unsigned trial = 0; trial < 3; ++trial)
    {
        context.WddmDma.Enabled = TRUE;
        context.StartupDmaQuarantined = FALSE;
        sdma->Submits = 0;
        CorruptTableReadback = trial == 1;
        HoldTableReadbackFence = trial == 2;
        const NTSTATUS expected[] = {STATUS_SUCCESS, STATUS_DATA_ERROR, STATUS_IO_TIMEOUT};
        rootWrites = RootWrites;
        assert(Ps4GpuProbeWddmPageTables(&device, 4) == expected[trial]);
        assert(WddmProbeFlushed[0] == 4 && WddmProbeFlushed[3] == (ULONG)expected[trial]);
        assert(RootWrites == rootWrites + (trial ? 0 : 2) && sdma->Submits == (trial ? 1 : 3));
        assert(context.StartupDmaQuarantined == (trial == 2));
        assert(context.WddmDma.Enabled == (trial != 2));
    }
    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    sdma->Submits = 0;
    device.LocalMemorySize = 9 * PAGE_SIZE;
    assert(Ps4GpuProbeWddmPageTables(&device, 4) == STATUS_INSUFFICIENT_RESOURCES && sdma->Submits == 0);
    device.LocalMemorySize = sizeof(NativeTable);
    assert(Ps4GpuProbeWddmPageTables(&device, 5) == STATUS_SUCCESS && sdma->Submits == 3);
    assert(NativeTable[0] == 0 && NativeTable[1] == (NATIVE_TABLE_MC + 2 * PAGE_SIZE + 1));
    assert(WddmProbeFlushed[0] == 5 && WddmProbeFlushed[1] == 3 && !gmc->Vms[vmid].Active);

    sdma->Submits = 0;
    sdma->FailPass = 2;
    ExpectedInvalidateMask = 1UL << 8;
    requests = TlbRequests;
    rootWrites = RootWrites;
    assert(Ps4GpuProbeWddmPageTables(&device, 6) == STATUS_IO_TIMEOUT && sdma->Submits == 2);
    assert(sdma->Vm[1] == 8 && TlbRequests == requests + 1 && RootWrites == rootWrites + 1);
    assert(gmc->Vms[8].Active && gmc->Vms[8].RootQuarantined && !gmc->Vms[vmid].Active);
    assert(context.StartupDmaQuarantined && !context.WddmDma.Enabled);
    ExpectedInvalidateMask = 0;

    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    context.WddmDma.Enabled = TRUE;
    context.StartupDmaQuarantined = FALSE;
    sdma->Submits = sdma->FailPass = 0;
    /* The negative control would be in range if either additional page were accepted. */
    ProbeVmRegisters[Ps4VmEndReg(1)] = PS4_GPUVM_MAX_PFN + 1;
    assert(Ps4GpuProbeWddmPageTables(&device, 7) == STATUS_DEVICE_CONFIGURATION_ERROR && sdma->Submits == 1);
    assert(!gmc->Vms[1].Active && RootPfns[1] == gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT);
    assert(!context.StartupDmaQuarantined && WddmProbeFlushed[3] == (ULONG)STATUS_DEVICE_CONFIGURATION_ERROR);
    ProbeVmRegisters[Ps4VmEndReg(1)] = PS4_GPUVM_MAX_PFN - 1;
    ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 1; /* Firmware left the context in one-level mode. */
    sdma->Submits = 0;
    assert(Ps4GpuProbeWddmPageTables(&device, 6) == STATUS_DEVICE_CONFIGURATION_ERROR && sdma->Submits == 1);
    assert(!gmc->Vms[8].Active && !context.StartupDmaQuarantined);
    ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 3;

    for (ULONG trial = 0; trial < 4; ++trial)
    {
        const ULONG mode = 7 + trial / 2;
        const BOOLEAN lostFence = (trial % 2) != 0;
        const ULONGLONG faultVa = mode == 7 ? PS4_GPUVM_MAX_BYTES + PAGE_SIZE : 4 * PAGE_SIZE;

        memset(gmc->Vms, 0, sizeof(gmc->Vms));
        context.WddmDma.Enabled = TRUE;
        context.StartupDmaQuarantined = FALSE;
        sdma->Submits = 0;
        sdma->FaultPass = lostFence ? 2 : 0;
        sdma->FailPass = lostFence ? 2 : 0;
        const NTSTATUS status = lostFence ? STATUS_IO_TIMEOUT : STATUS_DATA_ERROR;
        assert(Ps4GpuProbeWddmPageTables(&device, mode) == status && sdma->Submits == 2);
        assert(sdma->Vm[1] == 1 && gmc->Vms[1].RootQuarantined == lostFence);
        assert(context.StartupDmaQuarantined == lostFence && context.WddmDma.Enabled != lostFence);
        assert(WddmProbeFlushed[0] == mode && WddmProbeFlushed[1] == 1 &&
               WddmProbeFlushed[3] == (ULONG)status);
        assert(WddmProbeFlushed[4] == (lostFence ? faultVa : 0));
    }
    for (unsigned trial = 0; trial < 5; ++trial)
    {
        const BOOLEAN drained = trial == 4;
        const BOOLEAN lateFence = trial >= 3;
        memset(gmc->Vms, 0, sizeof(gmc->Vms));
        RootPfns[vmid] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
        gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
        GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
        GfxRegisters[mmCP_ME_CNTL] = 0;
        gfx->ProbeSubmits = 0;
        gfx->ProbeLostFence = trial == 0 || lateFence ? 2 : 0;
        ProbeLateGfxFence = lateFence ? 2 : 0;
        ProbeStuckGfxRing = trial == 1 ? 2 : 0;
        ProbeStuckGfxDma = trial == 2 ? 2 : 0;
        ProbeStuckGfxHub = trial == 3 ? 2 : 0;
        sdma->Submits = 0;
        context.StartupDmaQuarantined = FALSE;
        context.WddmDma.Enabled = TRUE;
        GfxFrontendReads = 0;
        assert(Ps4GpuProbeWddmPageTables(&device, 13) == STATUS_IO_TIMEOUT && gfx->ProbeSubmits == 2);
        assert(GfxFrontendReads == 20); /* five registers before and after each of the two IBs */
        assert(sdma->Submits == 0 && gmc->Vms[vmid].RootQuarantined == !drained);
        assert(context.StartupDmaQuarantined == !drained && context.WddmDma.Enabled == drained);
        assert(RootPfns[vmid] == (drained ? gmc->IdleVmPageDir.GpuMcAddr : NATIVE_TABLE_MC) >> PAGE_SHIFT);
        assert(WddmProbeFlushed[1] == 1 && WddmProbeFlushed[3] == (ULONG)STATUS_IO_TIMEOUT);
        assert(Ps4Gfx7CheckDrained(gfx) == (drained ? STATUS_SUCCESS : STATUS_DEVICE_BUSY));
        if (!drained)
            assert(Ps4Gmc7VmReleaseReservedRoot(gmc, vmid, TRUE) == STATUS_DEVICE_NOT_READY);
        GfxRegisters[mmCP_STAT] = GfxRegisters[mmMC_HUB_MISC_IDLE_STATUS] = 0;
    }
    ProbeStuckGfxRing = ProbeStuckGfxDma = ProbeStuckGfxHub = ProbeLateGfxFence = 0;
    for (unsigned trial = 0; trial < 3; ++trial)
    {
        BypassGfxHold = trial == 1;
        LoseGfxRelease = trial == 2;
        ProbeStuckGfxRing = LoseGfxRelease ? 1 : 0;
        gfx->ProbeSubmits = gfx->ProbeLostFence = 0;
        gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
        GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
        GfxRegisters[mmCP_ME_CNTL] = 0;
        sdma->Submits = 0;
        context.StartupDmaQuarantined = FALSE;
        context.WddmDma.Enabled = TRUE;
        rootWrites = RootWrites;
        requests = TlbRequests;
        const NTSTATUS status = BypassGfxHold ? STATUS_DATA_ERROR :
                                LoseGfxRelease ? STATUS_IO_TIMEOUT : STATUS_SUCCESS;
        const BOOLEAN published = Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 19);
        assert(published == (status == STATUS_SUCCESS));
        assert(sdma->Submits == 0 && gfx->ProbeSubmits == 1 && ProbeGfxGate == NULL);
        assert(RootWrites == rootWrites && TlbRequests == requests);
        assert(context.StartupDmaQuarantined == LoseGfxRelease &&
               context.WddmDma.Enabled != LoseGfxRelease);
        assert(WddmProbeFlushed[0] == 19 && WddmProbeFlushed[1] == 0 &&
               WddmProbeFlushed[2] == Ps4WddmGpuVaFinished && WddmProbeFlushed[3] == (ULONG)status);
    }
    ProbeStuckGfxRing = 0;
    BypassGfxHold = LoseGfxRelease = FALSE;
    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    gfx->ProbeSubmits = gfx->ProbeLostFence = 0;
    gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
    GfxRegisters[mmCP_ME_CNTL] = 0;
    ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] = FirmwareContextDisable;
    PfpHaltEdges = PfpResumeEdges = 0;
    context.StartupDmaQuarantined = FALSE;
    context.WddmDma.Enabled = TRUE;
    assert(Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 20));
    assert(gfx->ProbeSubmits == 1 && PfpHaltEdges == 1 && PfpResumeEdges == 1 &&
           !(GfxRegisters[mmCP_ME_CNTL] & CP_ME_CNTL_PFP_HALT));
    assert(!context.StartupDmaQuarantined && context.WddmDma.Enabled);
    assert(WddmProbeFlushed[0] == 20 && WddmProbeFlushed[3] == STATUS_SUCCESS);
    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    RootPfns[1] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
    gfx->ProbeSubmits = gfx->ProbeLostFence = 0;
    gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = gfx->GfxRing.WptrDwords;
    GfxRegisters[mmCP_ME_CNTL] = 0;
    gmc->PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3;
    ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] = FirmwareContextDisable;
    PfpHaltEdges = PfpResumeEdges = 0;
    context.StartupDmaQuarantined = FALSE;
    context.WddmDma.Enabled = TRUE;
    ULONG probeMask = 0;
    const NTSTATUS maskStatus = Ps4Gmc7SetIsolationProbeMask(gmc, &probeMask, FALSE);
    assert(maskStatus == STATUS_SUCCESS);
    assert(Ps4Gmc7SetIsolationProbeMask(gmc, &probeMask, TRUE) == STATUS_SUCCESS);
    const BOOLEAN translatedPublished = Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 21);
    assert(translatedPublished);
    assert(gfx->ProbeSubmits == 3 && PfpHaltEdges == 2 && PfpResumeEdges == 2 &&
           !(GfxRegisters[mmCP_ME_CNTL] & CP_ME_CNTL_PFP_HALT));
    assert(!context.StartupDmaQuarantined && context.WddmDma.Enabled && !gmc->Vms[1].Active);
    assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == FirmwareContextDisable);
    assert(WddmProbeFlushed[0] == 21 && WddmProbeFlushed[1] == 3 &&
           WddmProbeFlushed[3] == STATUS_SUCCESS);

    memset(gmc->Vms, 0, sizeof(gmc->Vms));
    RootPfns[1] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
    gfx->ProbeSubmits = gfx->ProbeLostFence = 0;
    gfx->GfxRing.CompletedFence = gfx->GfxRing.NextFence;
    GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] =
        gfx->GfxRing.WptrDwords;
    ProbeResetCalls = ProbeRestartCalls = 0;
    context.WddmDma.TdrResets = 0;
    assert(Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 22));
    assert(gfx->ProbeSubmits == 3 && ProbeResetCalls == 1 &&
           ProbeRestartCalls == 1 && context.WddmDma.TdrResets == 1 &&
           ProbeGfxGate == NULL);
    assert(!context.StartupDmaQuarantined && context.WddmDma.Enabled &&
           !gmc->Vms[1].Active);
    assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == FirmwareContextDisable);
    assert(WddmProbeFlushed[0] == 22 && WddmProbeFlushed[1] == 1 &&
           WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
           WddmProbeFlushed[3] == STATUS_SUCCESS);

    for (ProbeFetchFault = FetchStalls; ProbeFetchFault <= FetchSkipped; ++ProbeFetchFault)
    {
        const BOOLEAN pass = ProbeFetchFault == FetchStalls;
        const ULONG resets = ProbeFetchFault != FetchSkipped;

        ProbeGfxIh = &context.Hw.Ih;
        memset(gmc->Vms, 0, sizeof(gmc->Vms));
        RootPfns[1] = gmc->IdleVmPageDir.GpuMcAddr >> PAGE_SHIFT;
        gfx->ProbeSubmits = 0;
        ProbeResetCalls = ProbeRestartCalls = 0;
        assert(Ps4GpuCanPublishVramAfterGpuVaProbe(&device, 23) == pass);
        assert(ProbeResetCalls == resets && ProbeRestartCalls == resets);
        assert(gfx->ProbeSubmits == (pass ? 3 : 2));
        assert(!context.StartupDmaQuarantined && !gmc->Vms[1].Active);
        assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == FirmwareContextDisable);
        assert(WddmProbeFlushed[0] == 23 && WddmProbeFlushed[1] == 1 &&
               WddmProbeFlushed[2] == Ps4WddmGpuVaFinished &&
               WddmProbeFlushed[3] == (ULONG)(pass ? STATUS_SUCCESS : STATUS_DATA_ERROR));
        assert(WddmProbeFlushed[4] == (ProbeFetchFault == FetchStallsSilently ? 0 :
               (ProbeFetchFault == FetchFaultsElsewhere ? 5 : 4) * PAGE_SIZE));
    }
    free(context.NativeTableTracking);
}

static void TestWddmGpuVaIsolation(ULONG mode)
{
    const struct {
        ULONG FailInvalidate, FailCopy, Submits, EndRun, Quarantined, InvalidateCount, FailRecovery;
        BOOLEAN DamagePeer;
        NTSTATUS Status;
    } trials[] = {
        {0, 0, 6, 6, 0, 7, 0, FALSE, STATUS_SUCCESS},
        {3, 0, 3, 3, 2, 4, 0, FALSE, STATUS_IO_TIMEOUT}, /* peer bind */
        {0, 4, 4, 3, 3, 3, 1, FALSE, STATUS_IO_TIMEOUT}, /* GFX still busy */
        {0, 4, 4, 3, 3, 3, 2, FALSE, STATUS_IO_TIMEOUT}, /* isolated recovery failed */
        {0, 4, 4, 3, 3, 3, 3, FALSE, STATUS_IO_TIMEOUT}, /* drain unconfirmed */
        {0, 4, 4, 3, 0, 5, 0, FALSE, STATUS_IO_TIMEOUT}, /* retire, then detach both roots */
        {4, 0, 5, 5, 1, 5, 0, FALSE, STATUS_IO_TIMEOUT}, /* detach before reuse */
        {5, 0, 5, 5, 1, 6, 0, FALSE, STATUS_IO_TIMEOUT}, /* bind replacement */
        {6, 0, 6, 6, 1, 7, 0, FALSE, STATUS_IO_TIMEOUT}, /* detach replacement */
        {7, 0, 6, 6, 2, 7, 0, FALSE, STATUS_IO_TIMEOUT}, /* detach peer */
        {0, 0, 4, 3, 0, 5, 0, TRUE,  STATUS_DATA_ERROR}, /* inactive target changed */
        {0, 0, 1, 1, 0, 0, 0, FALSE, STATUS_DEVICE_BUSY}, /* VMID 2 range changed */
        {0, 0, 1, 1, 0, 0, 0, FALSE, STATUS_IO_DEVICE_ERROR}, /* unmask write lost */
        {0, 0, 1, 1, 0, 2, 0, FALSE, STATUS_IO_DEVICE_ERROR}, /* mask reapplied during bind */
        {0, 0, 6, 6, 0, 7, 0, FALSE, STATUS_IO_DEVICE_ERROR}, /* restore write lost */
        {0, 0, 4, 3, 0, 5, 0, FALSE, STATUS_DATA_ERROR}, /* stale primary IB on peer */
        {0, 0, 6, 5, 0, 7, 0, FALSE, STATUS_DATA_ERROR}  /* stale primary IB after reuse */
    };
    const ULONG idle = 0xf00100000ULL >> PAGE_SHIFT;
    const ULONG base = NATIVE_TABLE_MC >> PAGE_SHIFT;

    const BOOLEAN gfxCopy = mode == 18;
    const BOOLEAN masked = mode == 17 || gfxCopy;
    for (ULONG trial = 0; trial < (masked ? RTL_NUMBER_OF(trials) : 11); ++trial)
    {
        PS4GPU_CONTEXT context = {.WddmDma = {.Initialized = TRUE, .Enabled = TRUE}};
        PPS4_GMC7_STATE gmc = &context.Hw.Gmc;
        PPS4_GFX7_STATE gfx = &context.Hw.Gfx;
        PPS4_SDMA_STATE sdma = &context.Hw.Sdma;
        SOFTGPU_DEVICE device = {.PlatformContext = &context, .LocalMemory = NativeTable,
                                 .LocalMemorySize = sizeof(NativeTable), .PhysicalDeviceObject = &context};
        ULONG wb[PS4_GMC7_WB_SLOTS] = {0};
        ULONG vmid;

        if (gfxCopy && trial != 0 && trial != 2 && trial != 5 && trial != 10 && trial != 13 && trial < 15)
            continue;
        gmc->PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3;
        gmc->GartReady = TRUE;
        gmc->MmioBase = RootPfns;
        gmc->MmioLength = sizeof(ProbeVmRegisters);
        gmc->IdleVmPageDir = (PS4_GPU_ALLOC){.Domain = 1, .Size = 2 * PAGE_SIZE,
                                            .GpuMcAddr = (ULONGLONG)idle << PAGE_SHIFT};
        gmc->WddmVramReserve = (PS4_VRAM_RESERVATION){.Size = sizeof(NativeTable),
            .CpuPhys = NATIVE_TABLE_CPU_PHYS, .GpuMcAddr = NATIVE_TABLE_MC};
        sdma->Gmc = gmc;
        sdma->Ih = &context.Hw.Ih;
        gfx->Gmc = gmc;
        if (gfxCopy)
        {
            gmc->Initialized = gfx->Initialized = gfx->GfxRing.Ready = TRUE;
            gmc->WbVa = wb;
            gfx->ProbeLostFence = trials[trial].FailCopy;
            GfxRegisters[mmCP_RB0_RPTR] = GfxRegisters[mmCP_RB0_WPTR] = 0;
        }
        context.Hw.Ih.Initialized = context.Hw.Ih.Enabled = TRUE;
        ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 3;
        ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] = masked ? FirmwareContextDisable : 0;
        for (ULONG id = 1; id < PS4_GMC7_MAX_VMIDS; ++id)
        {
            ProbeVmRegisters[Ps4VmStartReg(id)] = 0;
            ProbeVmRegisters[Ps4VmEndReg(id)] = PS4_GPUVM_MAX_PFN - 1;
            RootPfns[id] = idle;
        }
        if (trial == 11)
            --ProbeVmRegisters[Ps4VmEndReg(2)];

        if (trial == 0)
        {
            device.LocalMemorySize -= PAGE_SIZE;
            assert(Ps4GpuProbeWddmPageTables(&device, mode) == STATUS_INSUFFICIENT_RESOURCES && sdma->Submits == 0);
            device.LocalMemorySize = sizeof(NativeTable);
            assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC, 1, FALSE, FALSE, &vmid) == STATUS_SUCCESS);
            assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC + PAGE_SIZE, 2, FALSE, TRUE, &vmid) ==
                   STATUS_DEVICE_BUSY && vmid == 0 && RootPfns[2] == idle);
            assert(Ps4Gmc7VmReleaseReservedRoot(gmc, 1, TRUE) == STATUS_SUCCESS);
        }
        CheckIsolation = TRUE;
        CheckMaskedIsolation = masked;
        DropContextDisableUnmask = trial == 12;
        ReapplyIsolationMask = trial == 13;
        DropContextDisableRestore = trial == 14;
        IsolationInvalidateCount = 0;
        ProbeRecoveryStep = 0;
        ProbeRecoveryFailAt = gfxCopy ? 0 : trials[trial].FailRecovery;
        sdma->FailPass = gfxCopy ? 0 : trials[trial].FailCopy;
        ProbeLateGfxFence = gfxCopy && trial == 5 ? gfx->ProbeLostFence : 0;
        FailTlbRequest = trials[trial].FailInvalidate ? TlbRequests + trials[trial].FailInvalidate : 0;
        CorruptInactiveTarget = trials[trial].DamagePeer;
        ProbeStaleIbRun = trial == 15 || trial == 16 ? trials[trial].EndRun : 0;
        assert(Ps4GpuProbeWddmPageTables(&device, mode) == trials[trial].Status);
        assert(sdma->Submits == (gfxCopy ? 0 : trials[trial].Submits) &&
               gfx->ProbeSubmits == (gfxCopy ? trials[trial].Submits : 0) &&
               IsolationInvalidateCount == trials[trial].InvalidateCount);
        assert(ProbeRecoveryStep == (sdma->FailPass ?
               (ProbeRecoveryFailAt ? ProbeRecoveryFailAt : 3) : 0));
        const BOOLEAN unsafeMask = masked && (trials[trial].Quarantined != 0 || DropContextDisableRestore);
        const BOOLEAN unsafe = trials[trial].Quarantined != 0 || unsafeMask;
        assert(context.StartupDmaQuarantined == unsafe &&
               context.WddmDma.Enabled == !unsafe);
        const ULONG expectedDisable = unsafeMask ? FirmwareContextDisable & ~6U :
                                      masked ? FirmwareContextDisable : 0;
        assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == expectedDisable);
        assert(WddmProbeFlushed[0] == mode && WddmProbeFlushed[1] == trials[trial].EndRun &&
               WddmProbeFlushed[2] == Ps4WddmGpuVaFinished && WddmProbeFlushed[3] == (ULONG)trials[trial].Status);
        for (ULONG id = 1; id <= 2; ++id)
        {
            const BOOLEAN kept = (trials[trial].Quarantined & (1U << (id - 1))) != 0;
            assert(gmc->Vms[id].RootQuarantined == kept);
            if (!kept)
                assert(!gmc->Vms[id].Active && gmc->Vms[id].PageDir.Size == 0 && RootPfns[id] == idle);
            else
                assert(Ps4Gmc7VmBindReservedRoot(gmc, NATIVE_TABLE_MC + 14 * PAGE_SIZE, id, FALSE, TRUE, &vmid) ==
                       STATUS_DEVICE_BUSY && vmid == 0);
        }
        if (trial == 0)
        {
            const typeof(*IsolationInvalidates) expected[] = {
                {2, base, idle}, {2, base, idle}, {4, base, base + 7}, {2, idle, base + 7},
                {2, base + 14, base + 7}, {2, idle, base + 7}, {4, idle, idle}
            };
            const ULONG targets[] = {6, 11, 13};
            const ULONG patterns[] = {0x5e31ba74, 0x8a18337c, ~0x8a18337cU};
            for (ULONG request = 0; request < RTL_NUMBER_OF(expected); ++request)
            {
                assert(IsolationInvalidates[request].Mask == expected[request].Mask);
                assert(IsolationInvalidates[request].Root1 == expected[request].Root1);
                assert(IsolationInvalidates[request].Root2 == expected[request].Root2);
            }
            for (ULONG i = 0; i < RTL_NUMBER_OF(targets); ++i)
            {
                const ULONG *page = (const ULONG *)((const UCHAR *)NativeTable + targets[i] * PAGE_SIZE);
                for (ULONG word = 0; word < PAGE_SIZE / sizeof(*page); ++word)
                    assert(page[word] == (patterns[i] ^ word));
            }
        }
        if (ProbeRecoveryFailAt != 0)
            assert(RootPfns[1] == base && RootPfns[2] == base + 7);
        CheckIsolation = CorruptInactiveTarget = FALSE;
        CheckMaskedIsolation = DropContextDisableRestore = DropContextDisableUnmask = ReapplyIsolationMask = FALSE;
        ProbeLateGfxFence = 0;
        ProbeStaleIbRun = 0;
        FailTlbRequest = 0;
        free(context.NativeTableTracking);
    }
}

static void TestWddmGartControl(void)
{
    for (ULONG trial = 0; trial < 11; ++trial)
    {
        const ULONG idle = 0x12000, root = 0x14000, start = 0xf40000, end = start + 511;
        PS4GPU_CONTEXT context = {.WddmDma = {.Initialized = TRUE, .Enabled = TRUE}};
        PPS4_GMC7_STATE gmc = &context.Hw.Gmc;
        PPS4_SDMA_STATE sdma = &context.Hw.Sdma;
        SOFTGPU_DEVICE device = {.PlatformContext = &context, .LocalMemory = NativeTable,
                                 .LocalMemorySize = sizeof(NativeTable), .PhysicalDeviceObject = &context};
        const NTSTATUS expected[] = {STATUS_SUCCESS, STATUS_DEVICE_BUSY, STATUS_IO_TIMEOUT,
                                     STATUS_IO_TIMEOUT, STATUS_IO_TIMEOUT, STATUS_IO_TIMEOUT,
                                     STATUS_DEVICE_CONFIGURATION_ERROR, STATUS_NOT_SUPPORTED,
                                     STATUS_SUCCESS, STATUS_IO_DEVICE_ERROR, STATUS_DATA_ERROR};
        const BOOLEAN keep = trial == 2 || trial == 4 || trial == 5 || trial == 9;
        const ULONG disable = trial >= 8 ? 0x82U : 0x80U;
        const ULONG requests = TlbRequests;

        memset(ProbeVmRegisters, 0, sizeof(ProbeVmRegisters));
        gmc->PciDeviceId = PS4_PCI_DEV_LIVERPOOL_3;
        gmc->GartReady = TRUE;
        gmc->MmioBase = RootPfns;
        gmc->MmioLength = sizeof(ProbeVmRegisters);
        gmc->GartMcBase = (ULONGLONG)start << PAGE_SHIFT;
        gmc->GartSize = 512 * PAGE_SIZE;
        gmc->WddmVramReserve.Size = sizeof(NativeTable);
        gmc->GartPtAlloc = (PS4_GPU_ALLOC){.Domain = PS4_GPU_ALLOC_DOMAIN_VRAM, .Size = PAGE_SIZE,
                                         .GpuMcAddr = (ULONGLONG)root << PAGE_SHIFT};
        gmc->IdleVmPageDir.GpuMcAddr = (ULONGLONG)idle << PAGE_SHIFT;
        RootPfns[0] = trial == 6 ? root + 1 : root;
        ProbeVmRegisters[Ps4VmStartReg(0)] = start;
        ProbeVmRegisters[Ps4VmEndReg(0)] = end;
        ProbeVmRegisters[mmVM_CONTEXT0_CNTL] = 0x02000001;
        ProbeVmRegisters[mmVM_CONTEXT1_CNTL] = 3;
        ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] = disable;
        DropContextDisableRestore = trial == 9;
        for (ULONG id = 1; id < PS4_GMC7_MAX_VMIDS; ++id)
        {
            RootPfns[id] = idle;
            ProbeVmRegisters[Ps4VmEndReg(id)] = PS4_GPUVM_MAX_PFN - 1;
        }
        gmc->Vms[8].Active = trial == 1;
        context.Hw.Gfx.Gmc = gmc;
        sdma->Gmc = gmc;
        sdma->Ih = &context.Hw.Ih;
        context.Hw.Ih.Initialized = context.Hw.Ih.Enabled = TRUE;
        ProbeRecoveryStep = 0;
        ProbeRecoveryFailAt = trial == 4 ? 2 : 0;
        sdma->FailPass = trial == 3 || trial == 4 ? 2 : 0;
        sdma->FaultPass = sdma->FailPass;
        FailTlbRequest = trial == 2 ? TlbRequests + 2 : trial == 5 ? TlbRequests + 3 : 0;

        ProbeSdmaOverflowPass = trial == 10 ? 2 : 0;
        assert(Ps4GpuProbeWddmPageTables(&device, trial >= 7 ? 16 : 15) == expected[trial]);
        ProbeSdmaOverflowPass = 0;
        assert(sdma->Submits == (trial == 1 || trial == 6 || trial == 7 ? 0 : trial == 2 ? 1 : 2));
        assert(context.StartupDmaQuarantined == keep && gmc->Vms[1].RootQuarantined == keep);
        assert((gmc->WddmVmProbeGart.Size != 0) == keep);
        assert(RootPfns[0] == (trial == 6 ? root + 1 : root));
        assert(RootPfns[1] == (trial == 4 ? root : idle));
        assert(ProbeVmRegisters[Ps4VmStartReg(1)] == (trial == 4 ? start : 0));
        assert(ProbeVmRegisters[Ps4VmEndReg(1)] == (trial == 4 ? end : PS4_GPUVM_MAX_PFN - 1));
        assert(ProbeVmRegisters[mmVM_CONTEXT1_CNTL] == (trial == 4 ? 0x02000001 : 3));
        assert(ProbeVmRegisters[mmVM_CONTEXTS_DISABLE] == (trial == 9 ? 0x80U : disable));
        if (trial == 2)
            assert(TlbRequests == requests + 2);
        Ps4Gmc7GttFree(gmc, &gmc->WddmVmProbeGart);
        DropContextDisableRestore = FALSE;
    }
}

static void TestGartHeadroom(void)
{
    ULONG bitmap = 0x42, first;
    PS4_GMC7_STATE gmc = {
        .Initialized = 1, .GartReady = 1, .AllocLock = 1, .GartBitmap = &bitmap,
        .GartUsedPages = 2, .GartPeakUsedPages = 2, .GartPeakEndPage = 7
    };
    PS4GPU_ESCAPE_QUERY_GART query = {0};
    assert(AllocateRealGartPages(&gmc, 3, &first) && first == 2);
    assert(!AllocateRealGartPages(&gmc, 2, &first));
    assert(AllocateRealGartPages(&gmc, 1, &first) && first == 0);
    gmc.AllocLock = 0;
    assert(Ps4Gmc7QueryGart(&gmc, &query) == STATUS_SUCCESS && !gmc.AllocLock);
    assert(query.CapacityPages == 8 && query.UsedPages == 6 && query.LargestFreePages == 1);
    assert(query.PeakUsedPages == 6 && query.PeakEndPage == 7 && query.FailedFits == 1);
    gmc.GartMdlInvalidationFailed = TRUE;
    assert(Ps4Gmc7QueryGart(&gmc, &query) == STATUS_DEVICE_NOT_READY && !gmc.AllocLock);
}

static void TestContiguousGartDetach(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0};
    typeof(*((PPS4_GMC7_STATE)0)) gmc = {
        .Initialized = 1, .GartReady = 1, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .GartMcBase = 0xf40000000ULL, .DummyPagePhys = 0x2000
    };
    typeof(*((PPS4_GPU_ALLOC)0)) slab;
    BOOLEAN retain;
    ULONG freed = Freed;

    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, 2 * PAGE_SIZE, &slab, &retain) == STATUS_SUCCESS);
    assert(!retain);
    assert((ptes[1] & PS4_GMC7_VM_PTE_SNOOPED) && (ptes[2] & PS4_GMC7_VM_PTE_SNOOPED));
    assert(Ps4Gmc7ConfirmGartTlb(&gmc) == STATUS_SUCCESS);
    assert(Ps4Gmc7GartUnmapExternal(&gmc, &slab) == STATUS_SUCCESS);
    assert(Freed == freed + 2 && slab.GpuMcAddr == 0 && gmc.GartUsedPages == 0);
    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, 2 * PAGE_SIZE, &slab, &retain) == STATUS_SUCCESS);
    assert(!retain);
    ULONGLONG address = slab.GpuMcAddr;
    InvalidateFails = 1;
    assert(Ps4Gmc7GartUnmapExternal(&gmc, &slab) == STATUS_IO_TIMEOUT);
    assert(Freed == freed + 2 && slab.GpuMcAddr == address && slab.PageCount == 2 && gmc.GartUsedPages == 2);
    assert(ptes[1] == 0x2001 && ptes[2] == 0x2001 && gmc.GartMdlInvalidationFailed);
    ULONG requests = TlbRequests;
    DeliverLateVmId0ResponseAtRequest = requests + 1;
    assert(Ps4Gmc7ConfirmGartTlb(&gmc) == STATUS_DEVICE_NOT_READY);
    assert(TlbRequests == requests && DeliverLateVmId0ResponseAtRequest == requests + 1);
    DeliverLateVmId0ResponseAtRequest = 0;

    InvalidateFails = 0;
    TlbResponse = 3; /* A late response cannot release the quarantined slab. */
    assert(Ps4Gmc7GartUnmapExternal(&gmc, &slab) == STATUS_DEVICE_NOT_READY);
    assert(Freed == freed + 2 && slab.GpuMcAddr == address && TlbRequests == requests);
}

/* WddmUnsnoopedRam changes the write-combined segment, never an MDL of cached pages. */
static void TestUnsnoopedSlab(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0};
    PS4_GMC7_STATE gmc = {
        .Initialized = TRUE, .GartReady = TRUE, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .DummyPagePhys = 0x2000, .UnsnoopedSlab = TRUE
    };
    PS4_GPU_ALLOC slab, pages;
    typeof(*((PMDL)0)) mdl = {.MdlFlags = MDL_PAGES_LOCKED, .ByteCount = PAGE_SIZE, .Pfn = {0x19}};
    ULONGLONG dma;
    BOOLEAN retain;

    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, PAGE_SIZE, &slab, &retain) == STATUS_SUCCESS);
    ULONGLONG pte = ptes[slab.GartStartPage];
    assert(!(pte & PS4_GMC7_VM_PTE_SNOOPED) && (pte & PS4_GMC7_PAGE_ADDR_MASK) == 0x12000);
    assert((pte & PS4_GMC7_VM_PTE_SYSTEM) && (pte & PS4_GMC7_VM_PTE_VALID) &&
           (pte & PS4_GMC7_VM_PTE_READABLE) && (pte & PS4_GMC7_VM_PTE_WRITEABLE));
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, 0, PAGE_SIZE, TRUE, &pages, &dma, &retain) == STATUS_SUCCESS);
    assert(ptes[pages.GartStartPage] & PS4_GMC7_VM_PTE_SNOOPED);
}

static void TestContiguousGartMapFailure(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0};
    PS4_GMC7_STATE gmc = {
        .Initialized = TRUE, .GartReady = TRUE, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .DummyPagePhys = 0x2000
    };
    PS4_GPU_ALLOC slab;
    BOOLEAN retain;
    ULONG reserved = Reserves;

    TlbResponse = 0;
    InvalidateFails = TRUE;
    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, PAGE_SIZE, &slab, &retain) == STATUS_IO_TIMEOUT);
    assert(retain && gmc.GartMdlInvalidationFailed && slab.Size == 0 &&
           gmc.GartUsedPages == 1 && ptes[1] == 0x2001 && Reserves == reserved + 1);
    InvalidateFails = FALSE;
    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, PAGE_SIZE, &slab, &retain) == STATUS_DEVICE_NOT_READY);
    assert(!retain && gmc.GartUsedPages == 1 && Reserves == reserved + 1);
    gmc.GartMdlInvalidationFailed = FALSE;
    gmc.MmioBase = NULL;
    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, PAGE_SIZE, &slab, &retain) == STATUS_DEVICE_NOT_READY);
    assert(!retain && gmc.GartUsedPages == 1 && Reserves == reserved + 1);
}

static void TestGttAllocInvalidation(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0};
    PS4_GMC7_STATE gmc = {
        .GartReady = TRUE, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .DummyPagePhys = 0x2000
    };
    PS4_GPU_ALLOC alloc;
    ULONG reserved = Reserves;

    TlbResponse = InvalidateFails = 0;
    assert(RealGttAlloc(&gmc, PAGE_SIZE, TRUE, &alloc) == STATUS_SUCCESS);
    assert(alloc.CpuVa == ProbeSystemIb && alloc.Size == PAGE_SIZE && gmc.GartUsedPages == 1);
    RealGttFree(&gmc, &alloc);
    assert(!ProbeSystemIb && !gmc.GartUsedPages);

    InvalidateFails = TRUE;
    assert(RealGttAlloc(&gmc, PAGE_SIZE, TRUE, &alloc) == STATUS_IO_TIMEOUT);
    assert(gmc.GartMdlInvalidationFailed && alloc.Size == 0 &&
           ProbeSystemIb != NULL && ptes[1] == 0x2001 && gmc.GartUsedPages == 1);
    assert(gmc.GartQuarantinedAlloc.CpuVa == ProbeSystemIb &&
           gmc.GartQuarantinedAlloc.Size == PAGE_SIZE &&
           gmc.GartQuarantinedAlloc.GartStartPage == 1 &&
           gmc.GartQuarantinedAlloc.PageCount == 1 &&
           gmc.GartQuarantinedAlloc.Domain == PS4_GPU_ALLOC_DOMAIN_GTT);
    assert(Reserves == reserved + 2);
    InvalidateFails = FALSE;
    assert(RealGttAlloc(&gmc, PAGE_SIZE, TRUE, &alloc) == STATUS_DEVICE_NOT_READY);
    assert(Reserves == reserved + 2 && gmc.GartUsedPages == 1);
    free(ProbeSystemIb);
    ProbeSystemIb = NULL;
    memset(&gmc.GartQuarantinedAlloc, 0, sizeof(gmc.GartQuarantinedAlloc));

    gmc.GartMdlInvalidationFailed = FALSE;
    gmc.GartUsedPages = 0;
    gmc.MmioBase = NULL;
    assert(RealGttAlloc(&gmc, PAGE_SIZE, TRUE, &alloc) == STATUS_DEVICE_NOT_READY);
    assert(!ProbeSystemIb && Reserves == reserved + 2);
    gmc.GartReady = FALSE;
    assert(RealGttAlloc(&gmc, PAGE_SIZE, TRUE, &alloc) == STATUS_SUCCESS);
    RealGttFree(&gmc, &alloc);
    assert(!ProbeSystemIb && !gmc.GartUsedPages);
}

static void TestGttFreeInvalidation(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0};
    PS4_GMC7_STATE gmc = {
        .GartReady = TRUE, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .DummyPagePhys = 0x2000, .GartUsedPages = 1
    };
    PS4_GPU_ALLOC alloc = {
        .Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .Size = PAGE_SIZE,
        .CpuPhys = 0x12000, .GartStartPage = 1, .PageCount = 1
    };
    ULONG freed = Freed;

    ProbeSystemIb = malloc(PAGE_SIZE);
    assert(ProbeSystemIb != NULL);
    alloc.CpuVa = ProbeSystemIb;
    TlbResponse = InvalidateFails = 0;
    RealGttFree(&gmc, &alloc);
    assert(ProbeSystemIb == NULL && Freed == freed + 1 &&
           gmc.GartUsedPages == 0 && alloc.Size == 0 && ptes[1] == 0x2001);

    ProbeSystemIb = malloc(PAGE_SIZE);
    assert(ProbeSystemIb != NULL);
    alloc = (PS4_GPU_ALLOC){.Domain = PS4_GPU_ALLOC_DOMAIN_GTT, .Size = PAGE_SIZE,
                            .CpuPhys = 0x12000, .CpuVa = ProbeSystemIb,
                            .GartStartPage = 1, .PageCount = 1};
    gmc.GartUsedPages = 1;
    ptes[1] = 0x12001;
    InvalidateFails = 1;
    RealGttFree(&gmc, &alloc);
    assert(ProbeSystemIb != NULL && Freed == freed + 1 && gmc.GartUsedPages == 1 &&
           gmc.GartMdlInvalidationFailed && alloc.CpuVa == ProbeSystemIb &&
           alloc.Size == PAGE_SIZE && ptes[1] == 0x2001 && !gmc.AllocLock);
    InvalidateFails = 0;
    ULONG requests = TlbRequests;
    RealGttFree(&gmc, &alloc);
    assert(TlbRequests == requests && ProbeSystemIb != NULL &&
           Freed == freed + 1 && gmc.GartUsedPages == 1 && alloc.Size == PAGE_SIZE);
    free(ProbeSystemIb);

    ProbeSystemIb = malloc(PAGE_SIZE);
    assert(ProbeSystemIb != NULL);
    alloc.CpuVa = ProbeSystemIb;
    gmc.GartMdlInvalidationFailed = FALSE;
    gmc.MmioBase = NULL;
    ptes[1] = 0x12001;
    RealGttFree(&gmc, &alloc);
    assert(gmc.GartMdlInvalidationFailed && ProbeSystemIb != NULL &&
           Freed == freed + 1 && ptes[1] == 0x12001 && alloc.Size == PAGE_SIZE);

    gmc.GartReady = FALSE;
    RealGttFree(&gmc, &alloc);
    assert(ProbeSystemIb != NULL && Freed == freed + 1 &&
           gmc.GartUsedPages == 1 && alloc.Size == PAGE_SIZE);
    gmc.GartMdlInvalidationFailed = FALSE; /* Exercise the non-quarantined stop path. */
    RealGttFree(&gmc, &alloc);
    assert(ProbeSystemIb == NULL && Freed == freed + 2 &&
           gmc.GartUsedPages == 0 && alloc.Size == 0);
    ProbeSystemIb = NULL;
}

int main(void)
{
    ULONGLONG ptes[PS4_GMC7_GART_PAGE_COUNT] = {0}, dma = 0;
    BOOLEAN retain = TRUE;
    typeof(*((PMDL)0)) mdl = { MDL_PAGES_LOCKED, 128, PAGE_SIZE * 3, {0x12, 0x76, 0x19, 0x20} };
    typeof(*((PPS4_GMC7_STATE)0)) gmc = {
        .Initialized = 1, .GartReady = 1, .GartBitmap = ptes, .GartPtVa = ptes,
        .MmioBase = ptes, .MmioLength = 4096, .GartMcBase = 0xf40000000ULL, .DummyPagePhys = 0x2000
    };
    typeof(*((PPS4_GPU_ALLOC)0)) alloc;

    ULONG response = 0;

    /* A response after the spin still confirms the same request. */
    InvalidateFails = 1;
    AcknowledgeAfterSleeps = 3;
    TlbSleeps = 0;
    Ps4Gmc7FlushGartTlb(&gmc);
    assert(!gmc.GartMdlInvalidationFailed && Stalls == 1000 && TlbSleeps == 3 && TlbRequests == 1);
    /* No response at all still fails, after one bounded wait. */
    gmc.AllocLock = 1;
    assert(Ps4Gmc7InvalidateTlbFresh(&gmc, 1, &response) == STATUS_IO_TIMEOUT);
    assert(TlbRequests == 2 && TlbSleeps > 3 && TlbSleeps <= 3 + PS4_GMC7_TLB_ACK_SLEEP_MS);
    /* A caller that may not block keeps the spin limit. */
    CurrentIrql = DISPATCH_LEVEL;
    TlbSleeps = 0;
    assert(Ps4Gmc7InvalidateTlbFresh(&gmc, 1, &response) == STATUS_IO_TIMEOUT && TlbSleeps == 0);
    CurrentIrql = PASSIVE_LEVEL;
    gmc.AllocLock = 0;
    InvalidateFails = Stalls = TlbRequests = Flushes = 0;

    TlbResponse = 3; /* Old VMID 0 acknowledgement plus another VMID's bit. */
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, FALSE, &alloc, &dma, &retain) == STATUS_SUCCESS);
    assert(dma == gmc.GartMcBase + PAGE_SIZE + 128 && alloc.PageCount == 2 && !retain);
    assert((ptes[1] & PS4_GMC7_PAGE_ADDR_MASK) == 0x76000 &&
           (ptes[2] & PS4_GMC7_PAGE_ADDR_MASK) == 0x19000 && ptes[3] == 0);
    assert((ptes[1] & (PS4_GMC7_VM_PTE_READABLE | PS4_GMC7_VM_PTE_WRITEABLE)) == PS4_GMC7_VM_PTE_READABLE &&
           (ptes[2] & (PS4_GMC7_VM_PTE_READABLE | PS4_GMC7_VM_PTE_WRITEABLE)) == PS4_GMC7_VM_PTE_READABLE);
    assert(Reserves == 1 && Flushes == 1 && TlbRequests == 1 && TlbResponse == 3);
    assert(Ps4Gmc7GartUnmapExternal(&gmc, &alloc) == STATUS_SUCCESS);
    assert(Freed == 2 && alloc.PageCount == 0 && ptes[1] == 0x2001 && ptes[2] == 0x2001);
    mdl.Pfn[2] = (PS4_GMC7_DMA_MAX_ADDR >> PAGE_SHIFT) + 1;
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) == STATUS_INVALID_ADDRESS);
    assert(Reserves == 1 && Flushes == 2 && dma == 0 && alloc.PageCount == 0 && !retain);
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, mdl.ByteCount - 1, 2, TRUE, &alloc, &dma, &retain) == STATUS_INVALID_PARAMETER);
    mdl.MdlFlags |= MDL_IO_SPACE;
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, 0, 1, TRUE, &alloc, &dma, &retain) == STATUS_INVALID_PARAMETER);
    assert(Ps4Gmc7GartMapExternalContiguous(&gmc, 0x12000, PAGE_SIZE + 1, &alloc, &retain) == STATUS_SUCCESS);
    assert(!retain);
    assert(alloc.CpuPhys == 0x12000 && alloc.PageCount == 2);
    assert((ptes[1] & PS4_GMC7_PAGE_ADDR_MASK) == 0x12000 &&
           (ptes[2] & PS4_GMC7_PAGE_ADDR_MASK) == 0x13000);
    mdl.MdlFlags = MDL_PAGES_LOCKED;
    mdl.Pfn[2] = 0x19;
    InvalidateFails = 1;
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) == STATUS_IO_TIMEOUT);
    assert(retain && dma == 0 && alloc.PageCount == 0 && Freed == 2 && ptes[1] == 0x2001 && Stalls == 1000);
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) == STATUS_DEVICE_NOT_READY);
    assert(!retain && Reserves == 3);
    gmc.GartMdlInvalidationFailed = 0;
    InvalidateFails = 0;
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) == STATUS_SUCCESS);
    assert((ptes[1] & PS4_GMC7_VM_PTE_WRITEABLE) && (ptes[2] & PS4_GMC7_VM_PTE_WRITEABLE));
    InvalidateFails = 1;
    assert(Ps4Gmc7GartUnmapExternal(&gmc, &alloc) == STATUS_IO_TIMEOUT);
    assert(Freed == 2 && alloc.PageCount == 2 && ptes[1] == 0x2001 && ptes[2] == 0x2001);
    gmc.GartMdlInvalidationFailed = 0;
    TlbResponse = 3;
    IgnoreAcknowledge = 1;
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) ==
           STATUS_DEVICE_HARDWARE_ERROR);
    assert(retain && TlbRequests == 6 && dma == 0 && Freed == 2);
    IgnoreAcknowledge = 0;

    gmc.GartMdlInvalidationFailed = 0;
    InvalidateFails = 1;
    TlbResponse = 3;
    Ps4Gmc7FlushGartTlb(&gmc);
    assert(gmc.GartMdlInvalidationFailed && gmc.AllocLock == 0 && TlbResponse == 2);
    TlbResponse = 3; /* A reset or legacy map may see the old request complete late. */
    InvalidateFails = 0;
    Ps4Gmc7FlushGartTlb(&gmc);
    assert(TlbResponse == 3 && gmc.AllocLock == 0);
    assert(Ps4Gmc7GartMapExternalMdl(&gmc, &mdl, PAGE_SIZE, PAGE_SIZE, TRUE, &alloc, &dma, &retain) ==
           STATUS_DEVICE_NOT_READY);
    assert(!retain && TlbRequests == 8 && dma == 0 && Freed == 2);
    assert(Ps4Gmc7ConfirmGartTlb(&gmc) == STATUS_DEVICE_NOT_READY && TlbRequests == 8);
    assert(gmc.GartMdlInvalidationFailed && TlbResponse == 3 && gmc.AllocLock == 0);
    TestGpuVmMap(&gmc);
    TestGpuVmRoot();
    TestGpuVmRetirement();
    TestWddmNativePageTable();
    TestSdmaGpuVaProbe();
    TestWddmGpuVaProbe();
    TestWddmGpuVaIsolation(14);
    TestWddmGpuVaIsolation(17);
    TestWddmGpuVaIsolation(18);
    TestGfxTranslatedIbOrdering();
    TestWddmGartControl();
    TestSdmaStartupRetry();
    TestGfxDrain();
    TestGfxResetProbe();
    TestGartForGfxReset();
    TestMecQueueOwnership();
    TestSmokeDoesNotReuseUnretiredBuffers();
    TestGfxSelfTestHoldsWriteback();
    TestSdmaWriteback();
    TestSdmaProbeRingFlush();
    TestSdmaStartupStop(0);
    TestSdmaStartupStop(1);
    TestSdmaRecoverVidMmFence();
    TestSdmaPartialVidMmCopy();
    TestSdmaDrainWaitsForMemory();
    TestSdmaDrainChecksPublishedPointer();
    TestSdmaSelfTestLifetime();
    TestContiguousGartDetach();
    TestUnsnoopedSlab();
    TestContiguousGartMapFailure();
    TestGartHeadroom();
    TestGttAllocInvalidation();
    TestGttFreeInvalidation();
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "gart-mdl.c"
    binary = Path(directory) / "gart-mdl"
    path.write_text(fixture)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", str(path),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
