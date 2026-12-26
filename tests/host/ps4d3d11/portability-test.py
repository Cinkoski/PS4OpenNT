#!/usr/bin/env python3
import argparse
from pathlib import Path
import re


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
root = parser.parse_args().root.resolve()

source = (root / "dll/directx/ps4d3d11/ps4d3d11.c").read_text()
header = (root / "dll/directx/ps4d3d11/ps4d3d11.h").read_text()
spec = (root / "dll/directx/ps4d3d11/ps4d3d11.spec").read_text()
cmake = (root / "dll/directx/ps4d3d11/CMakeLists.txt").read_text()

assert "OpenAdapter10(ptr)" in spec
assert "OpenAdapter10_2(ptr)" in spec
assert "Ps4D3d11SetLinkageSignatureV1" not in spec
assert "HOSTBOUND" not in cmake
assert "const DXGI_DDI_BASE_CALLBACKS *DXGICallbacks" in header
assert "Dev->DXGICallbacks =\n        pCreateData->DXGIBaseDDI.pDXGIBaseCallbacks;" in source
assert "Dev->DXGICallbacks->pfnPresentCb" in source
assert "return Dev->CommandOffset != 0 ? Ps4FlushCommandBuffer(Dev) : S_OK;" in source
assert "pfnGetSupportedVersions = Ps4GetSupportedVersions" in source
assert "pfnGetCaps = Ps4GetCaps" in source
assert "D3D11_1_DDI_SUPPORTED" in source
assert "Ps4PopulateDeviceFuncs11_1(\n            pCreateData->p11_1DeviceFuncs)" in source
assert "pfnCheckDirectFlipSupport =\n        Ps4CheckDirectFlipSupport11_1" in source
assert "pfnClearView = Ps4ClearView11_1" in source
assert "pfnDynamicConstantBufferMapNoOverwrite =\n        Ps4ResourceMap" in source
assert "PS4D3D11_ADVERTISE_FEATURE_LEVEL_11 requires" in cmake
assert "PS4D3D11_OFFLINE_FL11_QUALIFIED=ON" in cmake
format_support = source[
    source.index("Ps4CheckFormatSupport(")
    : source.index("static VOID APIENTRY\nPs4CheckMultisampleQualityLevels")
]
unknown_format = format_support[
    format_support.index("case DXGI_FORMAT_UNKNOWN:")
    : format_support.index("case DXGI_FORMAT_NV12:")
]
for invariant in (
    "D3D11_1DDI_FORMAT_SUPPORT_BUFFER",
    "D3D11_1DDI_FORMAT_SUPPORT_UAV_WRITES",
    "D3DWDDM2_0DDI_FORMAT_SUPPORT_UAV_READS",
):
    assert invariant in unknown_format
direct_flip = source[
    source.index("Ps4CheckDirectFlipSupport11_1(")
    : source.index("Ps4ClearView11_1(")
]
for invariant in (
    "CheckFlags == 0",
    "Application->HasSoftGpuPrivate",
    "Dwm->HasSoftGpuPrivate",
    "Ps4IsBgraOrBgrxFormat",
    "Application->Subresources[0].RowPitch ==",
):
    assert invariant in direct_flip

device_funcs_11_1 = source[
    source.index("Ps4PopulateDeviceFuncs11_1(")
    : source.index("static VOID\nPs4InitDefaultDeviceStates")
]
device_funcs_11_1 = re.sub(r"\s+", " ", device_funcs_11_1)
for field, callback in {
    "pfnDefaultConstantBufferUpdateSubresourceUP":
        "Ps4ResourceUpdateSubresourceUP11_1",
    "pfnVsSetConstantBuffers": "Ps4VsSetConstantBuffers11_1",
    "pfnPsSetConstantBuffers": "Ps4PsSetConstantBuffers11_1",
    "pfnGsSetConstantBuffers": "Ps4GsSetConstantBuffers11_1",
    "pfnHsSetConstantBuffers": "Ps4HsSetConstantBuffers11_1",
    "pfnDsSetConstantBuffers": "Ps4DsSetConstantBuffers11_1",
    "pfnCsSetConstantBuffers": "Ps4CsSetConstantBuffers11_1",
    "pfnResourceCopyRegion": "Ps4ResourceCopyRegion11_1",
    "pfnResourceUpdateSubresourceUP":
        "Ps4ResourceUpdateSubresourceUP11_1",
    "pfnResourceConvertRegion": "Ps4ResourceConvertRegion11_1",
    "pfnFlush": "Ps4Flush11_1",
    "pfnRelocateDeviceFuncs": "Ps4RelocateDeviceFuncs11_1",
    "pfnCalcPrivateBlendStateSize":
        "Ps4CalcPrivateBlendStateSize11_1",
    "pfnCreateBlendState": "Ps4CreateBlendState11_1",
    "pfnCalcPrivateRasterizerStateSize":
        "Ps4CalcPrivateRasterizerStateSize11_1",
    "pfnCreateRasterizerState": "Ps4CreateRasterizerState11_1",
    "pfnCalcPrivateShaderSize": "Ps4CalcPrivateShaderSize11_1",
    "pfnCreateVertexShader": "Ps4CreateVertexShader11_1",
    "pfnCreateGeometryShader": "Ps4CreateGeometryShader11_1",
    "pfnCreatePixelShader": "Ps4CreatePixelShader11_1",
    "pfnCalcPrivateGeometryShaderWithStreamOutput":
        "Ps4CalcPrivateGeometryShaderWithStreamOutput11_1",
    "pfnCreateGeometryShaderWithStreamOutput":
        "Ps4CreateGeometryShaderWithStreamOutput11_1",
    "pfnCreateHullShader": "Ps4CreateHullShader11_1",
    "pfnCreateDomainShader": "Ps4CreateDomainShader11_1",
    "pfnCalcPrivateTessellationShaderSize":
        "Ps4CalcPrivateTessellationShaderSize11_1",
}.items():
    assert f"Functions->{field} = {callback}" in device_funcs_11_1

clear_view = source[
    source.index("Ps4ClearView11_1(")
    : source.index("Ps4PopulateDeviceFuncs11_1")
]
assert "Ps4ClearRenderTargetRect" in clear_view
assert "Ps4ClearDepthStencilRect" in clear_view
assert "Ps4ClearUnorderedAccessViewRect" in clear_view
assert "D3D10_DDI_CLEAR_DEPTH" in clear_view
assert "D3D10_DDI_CLEAR_STENCIL" not in clear_view
assert "for (i = 0; i < ClearCount; ++i)" in clear_view

for helper, feature in (
    ("Ps4ClearRenderTargetRect", "PS4_WDDM_3D_CMD_VERSION_MSAA_COLOR"),
    ("Ps4ClearDepthStencilRect", "PS4_WDDM_3D_CMD_VERSION_MSAA_DEPTH"),
    ("Ps4ClearUnorderedAccessViewRect", "Ps4EncodeClearUavUint"),
):
    body = source[
        source.index(helper + "(")
        : source.index("\n}\n", source.index(helper + "(")) + 3
    ]
    assert feature in body
assert clear_view.count("Ps4ClearRenderTargetRect") == 1
assert clear_view.count("Ps4ClearDepthStencilRect") == 1
assert clear_view.count("Ps4ClearUnorderedAccessViewRect") == 1
uav_rect = source[
    source.index("Ps4ClearUnorderedAccessViewRect(")
    : source.index("static HRESULT\nPs4RecordQuerySample")
]
assert "Uav->IsRawBuffer || Uav->IsStructuredBuffer" in uav_rect
assert "ClearBits[0] = Ps4WddmFloatToClearInteger(" in uav_rect

table = source[
    source.index("Ps4PopulateDeviceFuncs(D3D11DDI_DEVICEFUNCS *f)")
    : source.index("static VOID\nPs4InitDefaultDeviceStates")
]
for field in (
    "pfnResourceCopyRegion",
    "pfnResourceUpdateSubresourceUP",
    "pfnCommandListExecute",
    "pfnCalcPrivateRasterizerStateSize",
    "pfnCreateRasterizerState",
    "pfnFlush",
):
    assert f"f->{field} =" in table

print("PASS: PS4 D3D11 preserves the standard UMD and DXGI callback contracts")
