#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise ATA completion, verification and polled recovery
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
parser.add_argument("--revision", help="Run the transfer completion regression on a Git revision")
args = parser.parse_args()
directory = "drivers/storage/port/storahci"
source = (subprocess.check_output(["git", "show", f"{args.revision}:{directory}/storahci.c"],
                                  cwd=args.root, text=True)
          if args.revision else (args.root / directory / "storahci.c").read_text())
header = (args.root / directory / "storahci.h").read_text()
fdo_source = (subprocess.check_output(
    ["git", "show", f"{args.revision}:drivers/storage/port/storport/fdo.c"],
    cwd=args.root, text=True)
    if args.revision else
    (args.root / "drivers/storage/port/storport/fdo.c").read_text())

assert "STORPORT_EXTENDED_FLAG_POLLED_ADAPTER" in source
assert "Range = AhciFindAbarRange(Adapter, ConfigInfo);" in source
assert "RtlCopyMemory(&Bar5, &Config[AHCI_PCI_ABAR_OFFSET], sizeof(Bar5));" in source
find_adapter = re.search(
    r"static\s+ULONG\s+NTAPI\s+AhciHwFindAdapter\((.*?)^}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not find_adapter:
    raise RuntimeError("could not find AhciHwFindAdapter")
find_adapter = find_adapter.group(1)
assert find_adapter.index("AhciFindAbarRange") < find_adapter.index("StorPortGetDeviceBase")
assert "Adapter->Polled = Adapter->Ps4Baikal;" in find_adapter
assert "Adapter->ReadOnly = Adapter->Ps4Baikal;" in find_adapter
assert re.search(r"SynchronizationModel\s*=\s*Adapter->Polled\s*\?\s*"
                 r"StorSynchronizeHalfDuplex\s*:\s*StorSynchronizeFullDuplex", find_adapter)
assert "Status == STATUS_NOT_FOUND &&" in fdo_source
assert "STORPORT_EXTENDED_FLAG_POLLED_ADAPTER" in fdo_source
query_relations = re.search(
    r"PortFdoQueryBusRelations\((.*?)^}",
    fdo_source,
    re.MULTILINE | re.DOTALL,
)
if not query_relations:
    raise RuntimeError("could not find PortFdoQueryBusRelations")
query_relations = query_relations.group(1)
assert "DeviceExtension->BusRescanPending = FALSE;" in query_relations
assert query_relations.index("DeviceExtension->BusRescanPending = FALSE;") < (
    query_relations.index("PortFdoScanBus(DeviceExtension)")
)
power = re.search(
    r"^NTSTATUS\nNTAPI\nPortFdoPower\((.*?)^\}", fdo_source,
    re.MULTILINE | re.DOTALL,
)
if not power:
    raise RuntimeError("could not find PortFdoPower")
power = power.group(1)
if "DeviceExtension->SystemPowerState == PowerSystemShutdown" not in power:
    raise RuntimeError("StorPort power-down must distinguish terminal shutdown")
if "STORPORT_EXTENDED_FLAG_POLLED_ADAPTER" not in power:
    raise RuntimeError("terminal drain ordering must be limited to polled adapters")
hold_closed = power.index("PortFdoHoldRequests(DeviceExtension, FALSE);")
hold = power.index("PortFdoHoldRequests(DeviceExtension, TRUE);")
first_stop = power.index("MiniportAdapterControl(")
if not hold_closed < first_stop < hold:
    raise RuntimeError("polled terminal shutdown must stop before draining requests")
if "AdapterControlStatus != ScsiAdapterControlSuccess" not in power:
    raise RuntimeError("polled terminal shutdown must avoid stopping the miniport twice")
stop_adapter = re.search(
    r"^AhciStopAdapter\((.*?)^\}", source, re.MULTILINE | re.DOTALL,
)
if not stop_adapter:
    raise RuntimeError("could not find AhciStopAdapter")
stop_adapter = stop_adapter.group(1)
assert "AhciCompletePolledCommand(Adapter, Port, SRB_STATUS_BUS_RESET);" in stop_adapter
start_io = re.search(
    r"static\s+BOOLEAN\s+NTAPI\s+AhciHwStartIo\((.*?)^}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not start_io:
    raise RuntimeError("could not find AhciHwStartIo")
start_io = start_io.group(1)
assert "StorPortAcquireSpinLock(Adapter, InterruptLock" in start_io
assert "if (Adapter->Polled && Port->DeviceType != AhciDeviceNone)" in start_io
assert "if (Adapter->ReadOnly" not in start_io
passive_init = re.search(
    r"static\s+BOOLEAN\s+NTAPI\s+AhciPassiveInitialize\((.*?)^}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not passive_init:
    raise RuntimeError("could not find AhciPassiveInitialize")
passive_init = passive_init.group(1)
assert "AhciStartPorts(DeviceExtension, TRUE)" in passive_init

stubs = r"""
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define _In_
#define VOID void
#define ASSERT assert
#define DPRINT1(...)
#define TRUE true
#define FALSE false
#define MAXULONG UINT32_MAX
#define min(a, b) ((a) < (b) ? (a) : (b))
#define SCSIOP_VERIFY 0x2f
#define SCSIOP_VERIFY12 0xaf
#define SCSIOP_VERIFY16 0x8f
#define SCSI_SENSE_ILLEGAL_REQUEST 5
#define SCSI_ADSENSE_ILLEGAL_BLOCK 0x21
typedef bool BOOLEAN;
typedef uint8_t *PUCHAR;
typedef uint32_t *PULONG;
typedef uint64_t ULONGLONG;
typedef struct { UCHAR Cdb[16], CdbLength, SrbStatus; ULONG DataTransferLength; }
    SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;
typedef union {
    struct {
        UCHAR Opcode;
        UCHAR Reserved1:1, ByteCheck:1, BlockVerify:1, Reserved2:1, DisablePageOut:1, VerifyProtect:3;
    } VERIFY16;
} CDB, *PCDB;
enum { SRB_STATUS_SUCCESS = 1, SRB_STATUS_ERROR = 4, SRB_STATUS_BUS_RESET = 0xe,
       SRB_STATUS_DATA_OVERRUN = 0x12, SRB_STATUS_COMMAND_TIMEOUT = 0xb };
typedef struct {
    ULONG Index;
    AHCI_FIS_H2D Fis;
    AHCI_COMMAND_HEADER *CommandList;
    AHCI_COMMAND_KIND ActiveKind;
    AHCI_OPERATION ActiveOperation;
    AHCI_RECOVERY_STATE RecoveryState;
    ULONGLONG RecoveryDeadline, CommandStartTime100ns, CommandTimeout100ns, SectorCount;
    BOOLEAN Lba48, ActiveIsLba0Read, LoggedLba0Read;
    ULONG RecoveryTaskFile;
    UCHAR RecoverySrbStatus, FailedError;
    PSCSI_REQUEST_BLOCK ActiveSrb, ResetSrb;
    unsigned char *SenseBuffer;
} AHCI_PORT, *PAHCI_PORT;
typedef struct { BOOLEAN Ps4Baikal, Polled, Stopped; } AHCI_ADAPTER, *PAHCI_ADAPTER;

static ULONG regs[0x40 / 4], writes;
static ULONGLONG now;
static unsigned scheduled, issued, completed, flushed, invalid_field, illegal_block;

static void AhciCompleteSrb(PAHCI_ADAPTER adapter, PSCSI_REQUEST_BLOCK srb, UCHAR status)
{
    assert(srb->SrbStatus == 0);
    srb->SrbStatus = status;
    completed++;
}
static void AhciIssueSrbFlush(PAHCI_ADAPTER adapter, PAHCI_PORT port, PSCSI_REQUEST_BLOCK srb)
{
    flushed++;
}
#define AhciCompletePassThrough(...) assert(false)
#define AhciCompleteWithSenseData(...) assert(false)
#define AhciCompleteFailedCommand(...) assert(false)
static void AhciCompleteWithSense(PAHCI_ADAPTER adapter, PSCSI_REQUEST_BLOCK srb,
                                 UCHAR key, UCHAR asc, UCHAR ascq)
{
    assert(key == SCSI_SENSE_ILLEGAL_REQUEST && asc == SCSI_ADSENSE_ILLEGAL_BLOCK);
    illegal_block++;
    AhciCompleteSrb(adapter, srb, SRB_STATUS_ERROR);
}
static void AhciInvalidField(PAHCI_ADAPTER adapter, PSCSI_REQUEST_BLOCK srb)
{
    invalid_field++;
    AhciCompleteSrb(adapter, srb, SRB_STATUS_ERROR);
}
static ULONG AhciGetBe32(const UCHAR *p)
{
    return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | (ULONG)p[2] << 8 | p[3];
}
static PAHCI_FIS_H2D AhciPrepareFis(PAHCI_PORT port, UCHAR command)
{
    memset(&port->Fis, 0, sizeof(port->Fis));
    port->Fis.Command = command;
    return &port->Fis;
}
static void AhciStartSrbCommand(PAHCI_ADAPTER adapter, PAHCI_PORT port,
                               PSCSI_REQUEST_BLOCK srb, AHCI_OPERATION operation, ULONG flags)
{
    assert(!flags && srb->DataTransferLength == 0);
    issued++;
}
static ULONGLONG KeQueryInterruptTimePrecise(ULONGLONG *counter) { return now; }
static ULONG AhciPortRead(PAHCI_ADAPTER adapter, PAHCI_PORT port, ULONG reg) { return regs[reg / 4]; }
static void AhciPortWrite(PAHCI_ADAPTER adapter, PAHCI_PORT port, ULONG reg, ULONG value)
{
    if (reg == AHCI_PX_CMD)
        value = (value & ~AHCI_PX_CMD_CR) | (regs[reg / 4] & AHCI_PX_CMD_CR);
    if (reg == AHCI_PX_SCTL && (value & AHCI_PX_SCTL_DET_COMRESET))
        assert(!(regs[AHCI_PX_CMD / 4] & (AHCI_PX_CMD_ST | AHCI_PX_CMD_CR)));
    regs[reg / 4] = value;
    writes++;
}
static void AhciWrite(PAHCI_ADAPTER adapter, ULONG reg, ULONG value) { }
static void AhciSchedulePollTimer(PAHCI_ADAPTER adapter) { scheduled++; }
static void AhciStartCommandEngine(PAHCI_ADAPTER adapter, PAHCI_PORT port)
{
    assert(!(regs[AHCI_PX_SCTL / 4] & AHCI_PX_SCTL_DET_MASK));
    assert(!(regs[AHCI_PX_CI / 4] & 1));
    regs[AHCI_PX_CMD / 4] |= AHCI_PX_CMD_ST;
}
"""

transfer = r"""
static void check_transfer(AHCI_OPERATION operation, ULONG expected, ULONG actual,
                           UCHAR status, ULONG bytes, unsigned flushes)
{
    AHCI_ADAPTER adapter = {0};
    SCSI_REQUEST_BLOCK srb = {.DataTransferLength = expected};
    AHCI_COMMAND_HEADER header = {.TransferredBytes = actual};
    AHCI_PORT port = {.ActiveOperation = operation, .ActiveSrb = &srb,
                      .ActiveKind = AhciCommandSrb, .CommandList = &header};
    flushed = completed = 0;
    AhciCommandDone(&adapter, &port);
    assert(srb.SrbStatus == status && srb.DataTransferLength == bytes);
    assert(flushed == flushes && completed == (status != 0));
    if (operation == AhciOperationWriteThenFlush && status == 0)
        assert(port.ActiveKind == AhciCommandSrb && port.ActiveSrb == &srb);
    else
        assert(port.ActiveKind == AhciCommandIdle && port.ActiveSrb == NULL);
}
"""

tests = r"""
static void verify(void)
{
    AHCI_ADAPTER adapter = {0};
    AHCI_PORT port = {.Lba48 = true, .SectorCount = 0x200000000ULL};
    SCSI_REQUEST_BLOCK srb = {.Cdb = {SCSIOP_VERIFY16, 0, 0, 0, 0, 1, 0x23, 0x45, 0x67, 0x89, 0, 1},
                              .CdbLength = 16};
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 1 && srb.SrbStatus == 0 && port.Fis.Command == ATA_CMD_VERIFY_EXT);
    assert(port.Fis.Device == ATA_DEVICE_LBA && port.Fis.Lba4 == 1 && port.Fis.Lba3 == 0x23);
    assert(port.Fis.Lba2 == 0x45 && port.Fis.Lba1 == 0x67 && port.Fis.Lba0 == 0x89);
    assert(port.Fis.CountExp == 0 && port.Fis.Count == 0);
    srb.Cdb[12] = 1;
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 1 && invalid_field == 1 && srb.SrbStatus == SRB_STATUS_ERROR);

    srb = (SCSI_REQUEST_BLOCK){.Cdb = {SCSIOP_VERIFY, 0, 0x0a, 0xbc, 0xde, 0xf0, 0, 1},
                               .CdbLength = 10};
    port.Lba48 = false;
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 2 && srb.SrbStatus == 0 && port.Fis.Command == ATA_CMD_VERIFY);
    assert(port.Fis.Device == 0x4a && port.Fis.Count == 0);
    port.SectorCount = 0xabcdef1;
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 2 && illegal_block == 1 && srb.SrbStatus == SRB_STATUS_ERROR);
    srb.SrbStatus = srb.Cdb[7] = 0;
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 2 && srb.SrbStatus == SRB_STATUS_SUCCESS);
    srb.SrbStatus = 0;
    srb.Cdb[1] = 2;
    AhciAtaVerify(&adapter, &port, &srb);
    assert(issued == 2 && invalid_field == 2 && srb.SrbStatus == SRB_STATUS_ERROR);
}

static void recovery(void)
{
    AHCI_ADAPTER adapter = {.Polled = true};
    SCSI_REQUEST_BLOCK data = {.DataTransferLength = 512}, reset = {0};
    AHCI_PORT port = {.ActiveKind = AhciCommandSrb, .ActiveSrb = &data, .ResetSrb = &reset};
    completed = 0;
    regs[AHCI_PX_CMD / 4] = AHCI_PX_CMD_ST | AHCI_PX_CMD_CR | AHCI_PX_CMD_FRE;
    regs[AHCI_PX_CI / 4] = 1;
    AhciBeginPolledRecovery(&adapter, &port, SRB_STATUS_COMMAND_TIMEOUT, 0);
    assert(scheduled == 1 && writes == 1 && !(regs[AHCI_PX_CMD / 4] & AHCI_PX_CMD_ST));
    assert(AhciAdvancePolledRecovery(&adapter, &port) && writes == 1 && completed == 0);
    now += 5000000;
    assert(AhciAdvancePolledRecovery(&adapter, &port) && writes == 1 && completed == 1);
    assert(port.ActiveSrb == &data && data.SrbStatus == 0 && reset.SrbStatus == SRB_STATUS_ERROR);
    regs[AHCI_PX_CMD / 4] &= ~AHCI_PX_CMD_CR;
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    assert(port.ActiveSrb == &data && data.SrbStatus == 0);
    assert(regs[AHCI_PX_SCTL / 4] & AHCI_PX_SCTL_DET_COMRESET);
    now += 9999;
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    assert(regs[AHCI_PX_SCTL / 4] & AHCI_PX_SCTL_DET_COMRESET);
    now++;
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    assert(!(regs[AHCI_PX_SCTL / 4] & AHCI_PX_SCTL_DET_COMRESET));
    regs[AHCI_PX_SSTS / 4] = AHCI_PX_SSTS_DET_PRESENT;
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    assert(!(regs[AHCI_PX_CMD / 4] & AHCI_PX_CMD_ST));
    regs[AHCI_PX_CI / 4] = 0;
    assert(!AhciAdvancePolledRecovery(&adapter, &port));
    assert(port.RecoveryState == AhciRecoveryIdle && regs[AHCI_PX_CMD / 4] & AHCI_PX_CMD_ST);
    assert(port.ActiveSrb == NULL && data.SrbStatus == SRB_STATUS_COMMAND_TIMEOUT);
    assert(data.DataTransferLength == 0 && completed == 2);
}

static void reset_never_ready(void)
{
    AHCI_ADAPTER adapter = {.Polled = true};
    SCSI_REQUEST_BLOCK data = {.DataTransferLength = 512}, reset = {0};
    AHCI_PORT port = {.ActiveKind = AhciCommandSrb, .ActiveSrb = &data, .ResetSrb = &reset};
    completed = 0;
    memset(regs, 0, sizeof(regs));
    regs[AHCI_PX_CMD / 4] = AHCI_PX_CMD_ST | AHCI_PX_CMD_FRE;
    regs[AHCI_PX_SSTS / 4] = AHCI_PX_SSTS_DET_PRESENT;
    regs[AHCI_PX_TFD / 4] = AHCI_PX_TFD_BSY;
    AhciBeginPolledRecovery(&adapter, &port, SRB_STATUS_BUS_RESET, 0);
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    now += 10000;
    assert(AhciAdvancePolledRecovery(&adapter, &port));
    now += 49999999;
    assert(AhciAdvancePolledRecovery(&adapter, &port) && completed == 0);
    now++;
    assert(!AhciAdvancePolledRecovery(&adapter, &port));
    assert(port.RecoveryState == AhciRecoveryFailed && !(regs[AHCI_PX_CMD / 4] & AHCI_PX_CMD_ST));
    assert(port.ActiveSrb == NULL && data.SrbStatus == SRB_STATUS_BUS_RESET);
    assert(port.ResetSrb == NULL && reset.SrbStatus == SRB_STATUS_ERROR && completed == 2);
}
"""

def extract(name, return_type):
    match = re.search(r"(?m)^" + name + r"\(\n.*?^\}", source, re.S)
    if not match:
        raise ValueError(f"{name} not found")
    return f"static {return_type}\n{match[0]}\n"


start = header.index("/* Generic host control */")
end = header.index("typedef struct _AHCI_FIS_D2H")
program = "#include <stdint.h>\n#include <stdbool.h>\n"
program += "typedef uint32_t ULONG;\ntypedef uint8_t UCHAR;\n"
program += header[start:end]
program += "#pragma pack(pop)\n"
program += re.search(r"(?m)^#define AHCI_SENSE_BUFFER_SIZE .*$", header)[0] + "\n"
for name in ("AHCI_OPERATION", "AHCI_COMMAND_KIND", "AHCI_RECOVERY_STATE"):
    program += re.search(r"(?s)typedef enum _" + name + r"\n.*?\} " + name + r";", header)[0] + "\n"
program += stubs + extract("AhciCommandDone", "VOID") + transfer
if not args.revision:
    for name in ("AhciSetFisRange", "AhciAtaVerify", "AhciBeginPolledRecovery",
                 "AhciCompletePolledCommand", "AhciCompletePolledReset"):
        program += extract(name, "VOID")
    program += extract("AhciAdvancePolledRecovery", "BOOLEAN") + tests
program += """
int main(void)
{
    check_transfer(AhciOperationData, 512, 512, SRB_STATUS_SUCCESS, 512, 0);
    check_transfer(AhciOperationData, 512, 0, SRB_STATUS_ERROR, 0, 0);
    check_transfer(AhciOperationWriteThenFlush, 512, 256, SRB_STATUS_ERROR, 256, 0);
    check_transfer(AhciOperationWriteThenFlush, 512, 512, 0, 512, 1);
    check_transfer(AhciOperationFlush, 512, 0, SRB_STATUS_SUCCESS, 512, 0);
"""
if not args.revision:
    program += "    verify();\n    recovery();\n    reset_never_ready();\n"
program += "    return 0;\n}\n"

with tempfile.TemporaryDirectory() as work:
    exe = str(Path(work) / "storahci-transfer")
    subprocess.run([args.cc, "-std=c99", "-Werror", "-x", "c", "-", "-o", exe],
                   input=program, text=True, check=True)
    subprocess.run([exe], check=True, cwd=work)

if not args.revision:
    port_header = (args.root / "drivers/storage/port/storport/precomp.h").read_text()
    miniport_source = (args.root / "drivers/storage/port/storport/miniport.c").read_text()

    def port_function(text, name):
        match = re.search(r"(?m)^" + name + r"\(\n.*?^\}", text, re.S)
        if not match:
            raise ValueError(f"{name} not found")
        return "static BOOLEAN\n" + match[0] + "\n"

    lock_fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define _In_
#define TRUE true
#define FALSE false
#define NULL ((void *)0)
#define DISPATCH_LEVEL 2
#define ASSERT assert
#define DPRINT(...)
#define UNREFERENCED_PARAMETER(x) ((void)(x))
#define AHCI_MAX_PORTS 1
#define SRB_FUNCTION_EXECUTE_SCSI 0
#define SRB_FUNCTION_FLUSH 1
#define SRB_FUNCTION_SHUTDOWN 2
#define SRB_FUNCTION_RESET_DEVICE 3
#define SRB_FUNCTION_RESET_LOGICAL_UNIT 4
#define SRB_FUNCTION_PNP 5
#define SRB_FUNCTION_POWER 6
#define SRB_FUNCTION_ABORT_COMMAND 7
#define SRB_STATUS_BUSY 8
#define SRB_STATUS_SUCCESS 9
#define SRB_STATUS_ERROR 10
#define SRB_STATUS_BUS_RESET 11
#define SRB_STATUS_INVALID_REQUEST 12
#define AhciDeviceNone 0
#define AhciDeviceAta 1
#define AhciCommandIdle 0
#define AhciRecoveryIdle 0
#define AhciRecoveryFailed 1
#define AhciRecoveryStopEngine 2
typedef bool BOOLEAN;
typedef unsigned char UCHAR;
typedef unsigned int ULONG;
typedef void *PVOID;
typedef struct { int DeviceType, ActiveKind, RecoveryState, RecoveryDeadline; void *ResetSrb; } AHCI_PORT, *PAHCI_PORT;
typedef struct { BOOLEAN Polled, ReadOnly, Stopped; ULONG PortsImplemented; AHCI_PORT Ports[1]; } AHCI_ADAPTER, *PAHCI_ADAPTER;
typedef struct { UCHAR Function, PathId; ULONG Length; UCHAR SrbStatus; } SCSI_REQUEST_BLOCK, *PSCSI_REQUEST_BLOCK;
typedef enum { StartIoLock, InterruptLock } STOR_SPINLOCK;
typedef struct { STOR_SPINLOCK Lock; } STOR_LOCK_HANDLE;
typedef enum { StorSynchronizeHalfDuplex, StorSynchronizeFullDuplex } STOR_SYNCHRONIZATION_MODEL;
typedef struct { BOOLEAN VirtualDevice; STOR_SYNCHRONIZATION_MODEL SynchronizationModel; } PORT_CONFIGURATION_INFORMATION;
typedef struct { AHCI_ADAPTER HwDeviceExtension; } MINIPORT_EXTENSION;
struct _FDO_DEVICE_EXTENSION;
typedef struct { BOOLEAN (*HwStartIo)(PVOID, PSCSI_REQUEST_BLOCK); } HW_INITIALIZATION_DATA;
typedef struct {
    struct _FDO_DEVICE_EXTENSION *DeviceExtension;
    HW_INITIALIZATION_DATA *InitData;
    MINIPORT_EXTENSION *MiniportExtension;
    PORT_CONFIGURATION_INFORMATION PortConfig;
} MINIPORT, *PMINIPORT;
typedef struct _FDO_DEVICE_EXTENSION {
    BOOLEAN DumpMode;
    ULONG PerfConcurrentChannels;
    int ChannelLock;
    MINIPORT Miniport;
} FDO_DEVICE_EXTENSION, *PFDO_DEVICE_EXTENSION;
static int InterruptHeld, StartHeld, ChannelHeld, InterruptAcquires, Calls;
static ULONG KeGetCurrentIrql(void) { return DISPATCH_LEVEL; }
static void PortAcquireSpinLock(PFDO_DEVICE_EXTENSION fdo, STOR_SPINLOCK lock, PVOID context, STOR_LOCK_HANDLE *handle)
{
    (void)fdo; (void)context; handle->Lock = lock;
    if (lock == InterruptLock) { assert(!InterruptHeld); InterruptHeld = 1; InterruptAcquires++; }
    else { assert(!StartHeld); StartHeld = 1; }
}
static void PortReleaseSpinLock(PFDO_DEVICE_EXTENSION fdo, STOR_LOCK_HANDLE *handle)
{
    (void)fdo;
    if (handle->Lock == InterruptLock) { assert(InterruptHeld); InterruptHeld = 0; }
    else { assert(StartHeld); StartHeld = 0; }
}
static FDO_DEVICE_EXTENSION *CurrentFdo;
static void StorPortAcquireSpinLock(PAHCI_ADAPTER a, STOR_SPINLOCK l, PVOID c, STOR_LOCK_HANDLE *h)
{ (void)a; PortAcquireSpinLock(CurrentFdo, l, c, h); }
static void StorPortReleaseSpinLock(PAHCI_ADAPTER a, STOR_LOCK_HANDLE *h)
{ (void)a; PortReleaseSpinLock(CurrentFdo, h); }
static void ExAcquireSpinLockSharedAtDpcLevel(int *lock) { (void)lock; assert(!ChannelHeld); ChannelHeld = 1; }
static void ExReleaseSpinLockSharedFromDpcLevel(int *lock) { (void)lock; assert(ChannelHeld); ChannelHeld = 0; }
static void PortFdoStartRequestIo(PFDO_DEVICE_EXTENSION fdo, PSCSI_REQUEST_BLOCK srb) { (void)fdo; (void)srb; }
static void AhciExecuteScsi(PAHCI_ADAPTER a, PSCSI_REQUEST_BLOCK s) { (void)a; (void)s; assert(InterruptHeld); Calls++; }
static void AhciCompleteSrb(PAHCI_ADAPTER a, PSCSI_REQUEST_BLOCK s, UCHAR status) { (void)a; s->SrbStatus = status; assert(InterruptHeld); Calls++; }
static void AhciAtaFlush(PAHCI_ADAPTER a, PAHCI_PORT p, PSCSI_REQUEST_BLOCK s) { (void)a; (void)p; (void)s; }
static void AhciBeginPolledRecovery(PAHCI_ADAPTER a, PAHCI_PORT p, UCHAR s, ULONG t) { (void)a; (void)p; (void)s; (void)t; }
static void AhciRecoverPort(PAHCI_ADAPTER a, PAHCI_PORT p, BOOLEAN b) { (void)a; (void)p; (void)b; }
"""
    lock_fixture += port_function(port_header, "PortStartIoSerialized")
    lock_fixture += port_function(port_header, "PortHalfDuplex")
    lock_fixture += extract("AhciHwStartIo", "BOOLEAN")
    lock_fixture += port_function(miniport_source, "MiniportStartIo")
    lock_fixture += r"""
static void run(BOOLEAN polled)
{
    FDO_DEVICE_EXTENSION fdo = {0};
    MINIPORT_EXTENSION hw = {0};
    HW_INITIALIZATION_DATA init = { .HwStartIo = AhciHwStartIo };
    SCSI_REQUEST_BLOCK srb = { .Function = SRB_FUNCTION_EXECUTE_SCSI };
    hw.HwDeviceExtension.Polled = polled;
    fdo.PerfConcurrentChannels = 1;
    fdo.Miniport.DeviceExtension = &fdo;
    fdo.Miniport.InitData = &init;
    fdo.Miniport.MiniportExtension = &hw;
    fdo.Miniport.PortConfig.SynchronizationModel = polled ? StorSynchronizeHalfDuplex : StorSynchronizeFullDuplex;
    CurrentFdo = &fdo;
    Calls = InterruptAcquires = 0;
    assert(MiniportStartIo(&fdo.Miniport, &srb));
    assert(Calls == 1 && InterruptAcquires == 1);
    assert(!InterruptHeld && !StartHeld && !ChannelHeld);
    srb.Function = 0xff;
    assert(MiniportStartIo(&fdo.Miniport, &srb));
    assert(Calls == 2 && InterruptAcquires == 2 && srb.SrbStatus == SRB_STATUS_INVALID_REQUEST);
    assert(!InterruptHeld && !StartHeld && !ChannelHeld);
}
int main(void) { run(TRUE); run(FALSE); return 0; }
"""
    with tempfile.TemporaryDirectory() as work:
        exe = str(Path(work) / "storahci-locking")
        subprocess.run([args.cc, "-std=c99", "-Werror", "-x", "c", "-", "-o", exe],
                       input=lock_fixture, text=True, check=True)
        subprocess.run([exe], check=True, cwd=work)
