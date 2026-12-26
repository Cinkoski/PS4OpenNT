#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise xHCI staging decisions for device-mapped segments
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
source = (pathlib.Path(args.root) / 'drivers/usb/usbxhci/usbxhci.c').read_text()
header = (pathlib.Path(args.root) / 'drivers/usb/usbxhci/usbxhci.h').read_text()
poll_mask = re.search(
    r'#define XHCI_QUIRK_POLL_XFERS_MASK\s+(.+?)(?=\n#define XHCI_BOUNCE_POOL_SLOTS)',
    header,
    re.S,
)
assert poll_mask and 'XHCI_QUIRK_BAIKAL' in poll_mask.group(1)
submit_control = re.search(
    r'(?ms)^static MPSTATUS\nXHCI_SubmitControlTransfer\(.*?^\}',
    source)
assert submit_control
assert submit_control.group(0).count(
    'Extension->Quirks & XHCI_QUIRK_BAIKAL') >= 3
assert submit_control.group(0).count(
    'Endpoint->EndpointProperties.DeviceSpeed < UsbSuperSpeed') >= 3
assert submit_control.group(0).count(
    'Control |= XHCI_TRB_CHAIN_BIT;') >= 5
assert '((Extension->Quirks & XHCI_QUIRK_NO_INTERRUPT) ||' in source
poll_work = re.search(r'(?ms)^static\nVOID\nXHCI_PollForWork\(.*?^\}\n', source)
assert poll_work
assert 'PollForWork enter' not in poll_work.group(0)
assert 'PollForWork return' not in source
assert re.search(
    r'XHCI_QUIRK_NO_INTERRUPT.*?Extension->RhIrqEnabled.*?UsbPortInvalidateRootHub',
    poll_work.group(0),
    re.S)
disable_irq = re.search(r'(?ms)^static\nVOID\nNTAPI\nXHCI_RH_DisableIrq\(.*?^\}\n', source)
assert disable_irq
assert 'if (!(Extension->Quirks & XHCI_QUIRK_NO_INTERRUPT))' in disable_irq.group(0)
scan_ports = re.search(r'(?ms)^static\nBOOLEAN\nXHCI_ScanPortStatusChanges\(.*?^\}\n', source)
assert scan_ports
assert 'ScanPortStatusChanges enter' not in scan_ports.group(0)
assert 'ScanPortStatusChanges return' not in scan_ports.group(0)
assert 'ScanPortStatusChanges port=' not in scan_ports.group(0)
assert 'ScanPortStatusChanges changed port=' in scan_ports.group(0)
sw_enum_complete = re.search(
    r'(?ms)^static VOID\nXHCI_CompleteSwEnumTransfer\(.*?^\}\n', source)
assert sw_enum_complete
assert sw_enum_complete.group(0).index('XHCI_DereferenceEndpointForSwEnum') < \
       sw_enum_complete.group(0).index('XhciRegPacket.UsbPortCompleteTransfer')
close_endpoint = re.search(
    r'(?ms)^static VOID NTAPI\nXHCI_CloseEndpoint\(.*?^\}\n', source)
assert close_endpoint
assert 'KeDelayExecutionThread' not in close_endpoint.group(0)
assert 'XHCI_PollForWork(Extension, FALSE)' in close_endpoint.group(0)
assert 'CurrentConnect != PreviousConnect' in scan_ports.group(0)
assert re.search(
    r'if \(PortSc & XHCI_PORTSC_CHANGE_MASK\)\s*'
    r'XHCI_HandlePortChange\(Extension, Port, FALSE\);\s*'
    r'else if \(Port <= XHCI_MAX_PORTS\)\s*'
    r'InterlockedOr\(\(volatile LONG \*\)&Extension->PortChangeMask\[Port\],\s*'
    r'XHCI_PORTSC_CSC\);',
    scan_ports.group(0),
    re.S)
functions = ''.join(
    re.search(r'(?ms)^static\n' + return_type + r'\n' + name + r'\(.*?^\}\n', source)[0]
    for return_type, name in (
        ('BOOLEAN', 'XHCI_Requires32BitDma'),
        ('ULONGLONG', 'XHCI_GetMaxDmaAddress'),
        ('BOOLEAN', 'XHCI_SgListHasHighAddress'),
        ('BOOLEAN', 'XHCI_UsesNonCoherentBounce'),
    )
)
mapping = re.search(r'(?ms)^static\nBOOLEAN\nXHCI_SgList(?:BouncedByHal|IsRemapped)\(.*?^\}\n', source)[0]
fixture = r'''
#include <stdint.h>
#include <stdio.h>
#define _In_
#define _In_opt_
#define _Out_opt_
#define FALSE 0
#define TRUE 1
#define XHCI_QUIRK_NON_COHERENT_DMA 1
#define XHCI_QUIRK_FORCE_32BIT_DMA 2
#define XHCI_QUIRK_BAIKAL 4
#define USBPORT_RES_DMA_WIDTH_SHIFT 8
#define USBPORT_RES_DMA_WIDTH_MASK (0xffu << USBPORT_RES_DMA_WIDTH_SHIFT)
typedef unsigned char BOOLEAN, *PUCHAR;
typedef unsigned int ULONG;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef struct { uint64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { ULONG Reserved; } USBPORT_RESOURCES, *PUSBPORT_RESOURCES;
typedef struct { int Supports64Bit, Quirks; PUSBPORT_RESOURCES Resources; }
    XHCI_EXTENSION, *PXHCI_EXTENSION;
typedef struct {
    PUCHAR MappedSystemVa;
    ULONG SgElementCount;
    struct { PHYSICAL_ADDRESS SgPhysicalAddress; ULONG SgOffset, SgTransferLength; } SgElement[2];
} LIST, *PUSBPORT_SCATTER_GATHER_LIST;
static unsigned char Buffer[2];
static PHYSICAL_ADDRESS Cpu[2];
static PHYSICAL_ADDRESS MmGetPhysicalAddress(PUCHAR p) { return Cpu[p - Buffer]; }
''' + mapping + functions + r'''
int main(void)
{
    XHCI_EXTENSION ext = {1, XHCI_QUIRK_NON_COHERENT_DMA};
    LIST sg = { .MappedSystemVa = Buffer, .SgElementCount = 2,
                .SgElement = {{{0x127d000}, 0, 1}, {{0x1294000}, 1, 1}} };
    Cpu[0] = sg.SgElement[0].SgPhysicalAddress;
    Cpu[1] = sg.SgElement[1].SgPhysicalAddress;
    if (!XHCI_UsesNonCoherentBounce(&ext, &sg)) return 1;
    Cpu[1].QuadPart = 0x1a07f44c0ULL;
    if (XHCI_UsesNonCoherentBounce(&ext, &sg)) {
        puts("xHCI bypassed a HAL-mapped segment on a 64-bit-capable controller");
        return 2;
    }
    ext.Supports64Bit = 0;
    Cpu[1].QuadPart = 0xc07f44c0ULL;
    if (XHCI_UsesNonCoherentBounce(&ext, &sg)) return 3;
    sg.SgElement[1].SgTransferLength = 0;
    if (!XHCI_UsesNonCoherentBounce(&ext, &sg)) return 4;
    USBPORT_RESOURCES resources = {.Reserved = 31u << USBPORT_RES_DMA_WIDTH_SHIFT};
    ext.Quirks = 0;
    ext.Supports64Bit = 1;
    ext.Resources = &resources;
    if (XHCI_GetMaxDmaAddress(&ext) != 0x7fffffffULL) return 5;
    resources.Reserved = 40u << USBPORT_RES_DMA_WIDTH_SHIFT;
    if (XHCI_GetMaxDmaAddress(&ext) != 0xffffffffffULL) return 6;
    ext.Quirks |= XHCI_QUIRK_BAIKAL;
    if (!XHCI_Requires32BitDma(&ext)) return 7;
    if (XHCI_GetMaxDmaAddress(&ext) != 0x7fffffffULL) return 8;
    return 0;
}
'''
with tempfile.TemporaryDirectory() as work:
    exe = pathlib.Path(work) / 'test'
    subprocess.run([args.cc, '-std=c99', '-x', 'c', '-', '-o', str(exe)],
                   input=fixture, text=True, check=True)
    subprocess.run([str(exe)], check=True)
