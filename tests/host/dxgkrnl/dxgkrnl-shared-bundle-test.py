#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise PS4 shared-resource bundle dispatch ownership
import argparse
import pathlib
import re

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
args = parser.parse_args()

source = (pathlib.Path(args.root) / 'drivers/directx/dxgkrnl/d3dkmt.c').read_text()
bundle = re.search(
    r'(?ms)^static NTSTATUS\nDxgkpOpenSharedBundle\(.*?^\}',
    source)
assert bundle, 'shared bundle handler not found'
body = bundle.group(0)
assert 'DxgkSharedResourceObjectType == NULL' in body
assert 'DxgkLookupDeviceByHandle(Packet->hDevice, &Adapter)' in body
assert 'ObReferenceObjectByHandle' in body
assert 'DxgkSharedResourceObjectType' in body
assert 'Resource->Adapter != Adapter' in body
assert '!Resource->NtSecuritySharing' in body
assert 'Packet->PrivateRuntimeData != 0' in body
assert 'Packet->PrivateRuntimeDataSize != 0' in body
assert 'DxgkKeyedMutexOpenShared' in body
assert 'Packet->hSyncObject = 0;' in body
share = re.search(
    r'(?ms)^static NTSTATUS\nDxgkpShareObjects\(.*?^\}',
    source)
assert share, 'shared object publisher not found'
share_body = share.group(0)
assert 'Packet->ObjectCount > D3DKMT_MAX_OBJECTS_PER_HANDLE' in share_body
assert 'DxgkKeyedMutexReferenceForSharing' in share_body
assert 'SharedObject->KeyedMutex = KeyedMutex' in share_body
assert source.count('case IOCTL_RXGK_OPENSHAREDBUNDLE:') == 3
dispatch = re.search(
    r'case IOCTL_RXGK_OPENSHAREDBUNDLE:.*?'
    r'return Status;\s*\n\s*\}',
    source[source.index('DxgkpDispatchBufferedIoctlWorker'):],
    re.S)
assert dispatch
assert 'KmtRequest->RequestorMode != KernelMode' in dispatch.group(0)
assert 'DxgkpOpenSharedBundle(Packet)' in dispatch.group(0)
assert 'RXGK_OPENSHAREDBUNDLE_PACKET_V1_SIZE' in dispatch.group(0)
assert re.search(
    r'case IOCTL_RXGK_RESOLVESHAREDRESOURCENTHANDLE:\s*'
    r'case IOCTL_RXGK_OPENSHAREDBUNDLE:',
    source)
assert 'sizeof(RXGK_OPENSHAREDBUNDLE_PACKET)' in source
print('dxgkrnl shared bundle: PASS')
