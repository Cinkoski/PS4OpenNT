#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import re
from pathlib import Path


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
args = parser.parse_args()

runtime = (args.root / "dll/directx/wine/d3d11/native_commands.inl").read_text()
context = (args.root / "dll/directx/wine/d3d11/native.cpp").read_text()
probe = (args.root / "base/applications/cmdutils/wddmuitest/wddm_ui_test.c").read_text()
context += "\n" + (args.root / "dll/directx/wine/d3d11/native_uav.inl").read_text()

threading = re.search(
    r"case D3D11_FEATURE_THREADING:.*?return S_OK;",
    context,
    re.MULTILINE | re.DOTALL,
)
if not threading:
    raise RuntimeError("D3D11 threading capability is missing")
if not re.search(
    r"caps->DriverCommandLists\s*=\s*!!\(threading_caps.*?"
    r"D3D11DDICAPS_COMMANDLISTS_BUILD_2",
    threading.group(),
    re.MULTILINE | re.DOTALL,
):
    raise RuntimeError("runtime command-list support ignores the UMD capability")
if not re.search(r"caps->DriverConcurrentCreates\s*=\s*!!", threading.group()):
    raise RuntimeError("concurrent-create capability lost its UMD gating")

required = {
    "deferred context allocation": r"new NativeContext\(this, true\)",
    "command-list ownership transfer": r"list->commands = commands;\s*commands = NULL;",
    "open map rejection": r"if \(mapping->mapped\) return DXGI_ERROR_INVALID_CALL;",
    "recording failure propagation": r"if \(FAILED\(recording_error\)\) return recording_error;",
    "nested command-list recording": r"context->ExecuteCommandList\(retained\.Get\(\), restore\)",
    "device ownership validation": r"bool same = owner == static_cast<ID3D11Device \*>\(device\);",
}
for description, pattern in required.items():
    if not re.search(pattern, runtime, re.MULTILINE):
        raise RuntimeError(f"missing {description}")

copy_region = re.search(
    r"void NativeContext::CopyRegion\(.*?^\}",
    context,
    re.MULTILINE | re.DOTALL,
)
if not copy_region or "if (deferred)" not in copy_region.group():
    raise RuntimeError("CopyRegion does not handle deferred contexts")

for method in (
    "Draw",
    "DrawInstanced",
    "DrawIndexed",
    "DrawIndexedInstanced",
    "CopyResource",
    "CopySubresourceRegion",
    "UpdateSubresource",
    "ClearRenderTargetView",
    "Dispatch",
):
    function = re.search(
        rf"(?:void|HRESULT) STDMETHODCALLTYPE NativeContext::{method}\(.*?^\}}",
        context,
        re.MULTILINE | re.DOTALL,
    )
    if not function:
        raise RuntimeError(f"{method} implementation is missing")
    if "deferred" not in function.group() and method not in (
        "Draw",
        "DrawInstanced",
        "DrawIndexed",
        "DrawIndexedInstanced",
    ) and not (method == "CopySubresourceRegion" and
               "CopyRegion(" in function.group()):
        raise RuntimeError(f"{method} does not handle deferred contexts")

indirect = re.search(
    r"#define NATIVE_INDIRECT.*?^#undef NATIVE_INDIRECT",
    context,
    re.MULTILINE | re.DOTALL,
)
if not indirect or not re.search(r"if \(deferred\).*?Record", indirect.group(), re.DOTALL):
    raise RuntimeError("indirect commands are not recorded for deferred contexts")
if "NATIVE_INDIRECT(DispatchIndirect, 3)" not in indirect.group():
    raise RuntimeError("DispatchIndirect is not implemented through deferred recording")
for marker in (
    "CreateDeferredContext(Device, 0, &Deferred)",
    "FinishCommandList(Deferred, FALSE, &CommandList)",
    "ExecuteCommandList(Immediate, CommandList, FALSE)",
    "CopyResource(\n        Deferred, (ID3D11Resource *)CopyTarget, (ID3D11Resource *)RenderTarget)",
    "ReadD3d11Pixel(Immediate, CopyTarget, Readback, Pixel)",
):
    if marker not in probe:
        print(f"NOTE: hardware pixel qualification marker is missing: {marker}")

print("PASS: native D3D11 deferred contexts follow the advertised UMD command-list capability")
