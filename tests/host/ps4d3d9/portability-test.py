#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
root = parser.parse_args().root.resolve()

umd = (root / "dll/directx/ps4d3d9/ps4d3d9.c").read_text()
header = (root / "dll/directx/ps4d3d9/ps4d3d9.h").read_text()
component_cmake = (root / "dll/directx/ps4d3d9/CMakeLists.txt").read_text()
spec = (root / "dll/directx/ps4d3d9/ps4d3d9.spec").read_text()
video = (root / "dll/directx/ps4d3d9/ps4d3d9_video.c").read_text()
inf = (root / "drivers/directx/ps4gpu/ps4gpu.inf").read_text()
platform = (root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()

assert "ps4_add_win32_dll(ps4d3d9" in component_cmake
assert "HOSTBOUND" not in component_cmake
assert "ps4d3d9_runtime.c" not in component_cmake
assert spec.split() == ["@", "stdcall", "OpenAdapter(ptr)"]
assert "Ps4D3d9CreateRuntime" not in header
assert "ps4d3d9_runtime" not in header
assert "d3dumdrt" not in component_cmake
assert "Args->DriverVersion = D3D_UMD_INTERFACE_VERSION" in umd
assert "Adapter->DriverVersion = D3D_UMD_INTERFACE_VERSION" in umd
assert "PS4_D3D9_DDI_INTERFACE_VERSION" not in header
assert "Args->Interface != PS4_D3D9_DDI_INTERFACE_VERSION" not in umd
assert "Args->Version != PS4_D3D9_DDI_INTERFACE_VERSION" not in umd
assert "Args->Interface != 9" in umd

assert "HRESULT APIENTRY\nOpenAdapter(D3DDDIARG_OPENADAPTER *Args)" in umd
assert "pfnRenderCb" in umd and "pfnPresentCb" in umd
assert "D3D_UMD_INTERFACE_VERSION == D3D_UMD_INTERFACE_VERSION_WDDM2_1_4" in umd
assert "DXGKDDI_INTERFACE_VERSION == 0x11007" in umd
assert "Funcs->pfnFlush1 = Ps4D3d9Flush1" in umd
assert "Funcs->pfnCheckCounterInfo = Ps4D3d9CheckCounterInfo" in umd
assert "Funcs->pfnUpdateSubresourceUP = Ps4D3d9UpdateSubresourceUP" in umd
assert "Funcs->pfnCheckDirectFlipSupport =" in umd
direct_flip = umd[
    umd.index("Ps4D3d9CheckDirectFlipSupport(")
    : umd.index("Ps4D3d9UpdateSubresourceUP(")
]
for invariant in (
    "Args->CheckDirectFlipFlags != 0",
    "!Dwm->Flags.Primary",
    "Application->Format != D3DDDIFMT_A8R8G8B8",
    "Application->Subresources[0].Layout.RowPitch",
):
    assert invariant in direct_flip
assert "D3DDDIMULTISAMPLE_NONE" in umd
assert "D3DMULTISAMPLE_2_SAMPLES" not in umd
assert "Ps4KmtOpenUvdRuntime" in umd
assert "pfnEscapeCb" in video or "pfnEscapeCb" in umd
assert "Ps4KmtUvdOpenDecoder" in video
assert "Ps4UvdExecuteDxvaH264" in video
assert "pfnCreateDecodeDevice" in video

umd_entry = (
    "UserModeDriverName,%REG_MULTI_SZ%,"
    "ps4d3d9.dll,ps4d3d11.dll,ps4d3d11.dll,\"<>\""
)
assert umd_entry in inf
assert "UserModeDriverNameWow,%REG_MULTI_SZ%,ps4d3d9.dll" in inf
assert (
    'L"ps4d3d9.dll\\0ps4d3d11.dll\\0ps4d3d11.dll\\0<>\\0"' in platform
)
assert "d3dumdrt.dll" not in umd
assert "ps4d3d9_try_native_create" not in component_cmake

shader = (root / "dll/directx/ps4d3d9/ps4d3d9_shader.c").read_text()
assert "VertexRhwPlain" in shader
assert "VertexRhwTextured" in shader
assert "D3DSIO_RCP" in shader
assert "D3DSP_REPLICATEALPHA" in shader

print("PASS: PS4 D3D9 exposes the standard UMD boundary without a LiberNT runtime frontend")
