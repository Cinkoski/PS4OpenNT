#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import re
from pathlib import Path


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
root = parser.parse_args().root.resolve()

softgpu = (root / "drivers/directx/ps4softgpu/softgpu.c").read_text()
header = (root / "drivers/directx/ps4softgpu/softgpu.h").read_text()
cmake = (root / "drivers/directx/ps4gpu/CMakeLists.txt").read_text()

required = (
    "DxgkDdiDescribeAllocation",
    "DxgkDdiCollectDbgInfo",
    "DxgkDdiGetNodeMetadata",
    "DxgkDdiResetFromTimeout",
    "DxgkDdiRestartFromTimeout",
    "DxgkDdiStopDeviceAndReleasePostDisplayOwnership",
    "DxgkDdiRenderKm",
    "DxgkDdiRenderGdi",
    "DxgkDdiQueryAdapterInfo",
)
for field in required:
    assert f"InitData.{field}" in softgpu, field

for function in (
    "SoftGpuDdiDescribeAllocation",
    "SoftGpuDdiCollectDbgInfo",
    "SoftGpuDdiStopDeviceAndReleasePostDisplayOwnership",
    "SoftGpuDdiRenderKm",
):
    assert function in softgpu
    assert function in header

caps = re.search(
    r"static const DXGK_DRIVERCAPS SOFTGPU_DRIVER_CAPS.*?^};",
    softgpu,
    re.MULTILINE | re.DOTALL,
)
assert caps
# WDDM rejects PreemptionAware or CancelCommandAware without MultiEngineAware,
# and MultiEngineAware makes every DMA DDI receive hContext instead of hDevice.
assert re.search(r"^    \.SchedulingCaps\.MultiEngineAware = 1,$",
                 re.sub(r"^#if.*?^#endif", "", caps.group(), flags=re.M | re.S), re.M)
for source in ("ps4softgpu/dma.c", "ps4gpu/ps4_wddm_dma.c"):
    text = (root / "drivers/directx" / source).read_text()
    assert not re.search(r"(SubmitCommand|Patch)->hDevice|PhysicalSubmit\.hDevice", text), source
assert ".SupportPerEngineTDR" in caps.group()
assert ".SupportNonVGA = 1" in caps.group()
assert ".SupportDirectFlip = 1" in caps.group()
assert ".FlipCaps.FlipOnVSyncMmIo = 0" in caps.group()

assert "SoftGpuDdiDescribeAllocation(" in softgpu
assert "STATUS_INVALID_HANDLE" in softgpu
assert "SoftGpuDdiCollectDbgInfo(" in softgpu
assert "SoftGpuBuildDiagnosticPayload" in softgpu
assert "SoftGpuDdiStopDeviceAndReleasePostDisplayOwnership(" in softgpu
assert "return SoftGpuDdiStopDevice(Device)" in softgpu
assert "PS4GPU_USE_WDK_DISPLIB" in cmake
assert "PS4GPU_WDK_DISPLIB" in cmake
assert "BufferOverflowK.lib" in cmake
assert "ntoskrnl.lib" in cmake
assert "PS4GPU_USE_WDK_DISPLIB=1" in cmake
assert "DXGKDDI_INTERFACE_VERSION_WDDM3_2_WDK_28000 0x11008" in softgpu
assert "#elif defined(PS4GPU_USE_WDK_DISPLIB)" in softgpu
assert "SOFTGPU_DECLARED_INTERFACE_VERSION == 0x11008" in softgpu
assert "DxgkInitialize selector=0x%08lx" in softgpu

print("PASS: required WDDM miniport callbacks and capabilities are registered")
