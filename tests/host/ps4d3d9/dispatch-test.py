#!/usr/bin/env python3
import argparse
from pathlib import Path


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
root = parser.parse_args().root.resolve()

main = (root / "dll/directx/wine/d3d9/d3d9_main.c").read_text()
dispatch = (root / "dll/directx/wine/d3d9/ps4d3d9_dispatch.c").read_text()
cmake = (root / "dll/directx/CMakeLists.txt").read_text()
inf = (root / "drivers/directx/ps4gpu/ps4gpu.inf").read_text()
platform = (root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
umd = (root / "dll/directx/ps4d3d9/ps4d3d9.c").read_text()
runtime = (root / "dll/directx/ps4d3d9/ps4d3d9_runtime.c").read_text()
video = (root / "dll/directx/ps4d3d9/ps4d3d9_video.c").read_text()
d3dumdrt = (root / "dll/directx/d3dumdrt/d3dumdrt.c").read_text()
d3dumdrt_spec = (root / "dll/directx/d3dumdrt/d3dumdrt.spec").read_text()


def function(source, name):
    marker = name + "("
    start = source.index(marker)
    while True:
        brace = source.find("{", start)
        semi = source.find(";", start)
        if semi < 0 or brace < semi:
            break
        start = source.index(marker, start + len(marker))
    end = source.find("\nstatic ", start + len(marker))
    return source[start:] if end < 0 else source[start:end]


for name in ("Direct3DCreate9(", "Direct3DCreate9Ex("):
    start = main.index(name)
    end = main.index("\n}", start)
    body = main[start:end]
    assert "d3d9_try_native_create" in body
    assert body.index("d3d9_try_native_create") < body.index("d3d9_init")

assert "KMTUMDVERSION_DX9" in dispatch
assert "KMTQAITYPE_PHYSICALADAPTERDEVICEIDS" in dispatch
assert "0x9923u" in dispatch and "0x9924u" in dispatch
assert 'L"ps4d3d9.dll"' in dispatch
assert "D3DERR_NOTAVAILABLE" in dispatch
assert "d3d9_init" not in dispatch
assert "ps4d3d9_dispatch.c" in (
    root / "dll/directx/wine/d3d9/CMakeLists.txt"
).read_text()
assert "add_subdirectory(ps4d3d9)" not in cmake
component_cmake = (root / "dll/directx/ps4d3d9/CMakeLists.txt").read_text()
assert "ps4_add_win32_dll(ps4d3d9" in component_cmake
assert "ps4_generate_module_definition(ps4d3d9" in component_cmake

umd_entry = "UserModeDriverName,%REG_MULTI_SZ%,ps4d3d9.dll,ps4d3d11.dll,ps4d3d11.dll,\"<>\""
assert umd_entry in inf
assert "UserModeDriverNameWow,%REG_MULTI_SZ%,ps4d3d9.dll" in inf
assert 'L"ps4d3d9.dll\\0ps4d3d11.dll\\0ps4d3d11.dll\\0<>\\0"' in platform
assert "RtlInitUnicodeString(&UserModeDriverNameValue, L\"UserModeDriverName\")" in platform
assert "RtlInitUnicodeString(&UserModeDriverNameWowValue, L\"UserModeDriverNameWow\")" in platform
assert "Ps4GpuSetDriverRegValueIfMissing(DriverKey, L\"UserModeDriverName\"" not in platform

assert "pfnRenderCb" in umd and "pfnPresentCb" in umd
assert "Ps4KmtCsSubmit" not in umd
assert "Ps4KmtBoCreate" not in umd
assert "PS4_D3D9_DDI_INTERFACE_VERSION == 0x5002" in umd
assert "D3D_UMD_INTERFACE_VERSION == D3D_UMD_INTERFACE_VERSION_WDDM2_1_4" in umd
assert "DXGKDDI_INTERFACE_VERSION == 0x11007" in umd
assert "sizeof(PS4_WDDM_3D_CMD) == 4376" in umd
assert "D3DUmdRtCreateDeviceCallbacksEx2" in runtime
assert "D3DUmdRtCreateDeviceCallbacksEx" in runtime
assert "CreateCallbacksEx2 != NULL ?" in runtime
assert "(UINT)sizeof(Device->Callbacks)" in runtime
assert "D3DUmdRtCreateDeviceCallbacksEx2" in d3dumdrt
assert "CallbackTableSize > sizeof(FullCallbacks)" in d3dumdrt
assert "CopyMemory(OutputCallbacks, &FullCallbacks, CallbackTableSize)" in d3dumdrt
assert "D3DUmdRtCreateDeviceCallbacksEx2" in d3dumdrt_spec
assert "Ps4D3d9DeviceIdSupported" in umd
assert "D3DDDIMULTISAMPLE_NONE" in umd
assert "D3DMULTISAMPLE_2_SAMPLES" not in umd
assert "Ps4KmtOpenUvdRuntime" in umd
assert "pfnEscapeCb" in video or "pfnEscapeCb" in umd
assert "Ps4KmtUvdOpenDecoder" in video
assert "Ps4UvdExecuteDxvaH264" in video
assert "pfnCreateDecodeDevice" in video
assert 'PciDeviceId == 0x9923u' in umd
assert "pfnPresent1" in umd

new_command = function(umd, "Ps4D3d9NewCommand")
assert "Op == PS4_3D_OP_DRAW" in new_command
assert "? PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS : 0UL" in new_command

# Lifetime regressions: execute no code from a module while unloading it,
# preserve wrappers after failed DDI teardown, and mirror all shader bindings.
release_runtime = function(runtime, "Ps4D3d9RuntimeRelease")
assert "FreeLibrary(Runtime->UmdModule)" not in release_runtime
assert "process shutdown" in release_runtime

release_swapchain = function(runtime, "Ps4D3d9SwapChainRelease")
assert release_swapchain.index("ParentOwned =") < release_swapchain.index(
    "HeapFree"
)
assert "if (!ParentOwned)" in release_swapchain
assert "SwapChain->ParentOwned" not in release_swapchain.split(
    "HeapFree", 1
)[1]

finalize_resource = function(runtime, "Ps4D3d9FinalizeRuntimeResource")
assert finalize_resource.index("if (FAILED(Hr))") < finalize_resource.index(
    "HeapFree"
)
resource_release = function(runtime, "Ps4D3d9ResourceRelease")
assert "EnterCriticalSection(&Device->TeardownLock)" in resource_release
assert resource_release.index(
    "EnterCriticalSection(&Device->TeardownLock)"
) < resource_release.index("Ps4D3d9FinalizeRuntimeResource(Resource)")
assert "for (;;)" in resource_release
assert "Sleep(1)" in resource_release
assert "InterlockedIncrement(&Resource->References)" not in resource_release
assert "DeferredResource" not in resource_release
device_release = function(runtime, "Ps4D3d9DeviceRelease")
assert device_release.index(
    "InterlockedDecrement(&Device->References)"
) < device_release.index("EnterCriticalSection(&Device->TeardownLock)")
assert "if (References != 0)" in device_release
assert "EnterCriticalSection(&Device->TeardownLock)" in device_release
assert "TeardownInProgress" in device_release
assert "for (;;)" in device_release
assert "Ps4D3d9FinalizeRuntimeDevice(Device)" in device_release
assert "InterlockedIncrement(&Device->References)" not in device_release
assert "DeferredResources" not in runtime
assert "CRITICAL_SECTION TeardownLock" in runtime
assert "InitializeCriticalSection(&Device->TeardownLock)" in runtime
assert "DeleteCriticalSection(&Device->TeardownLock)" in runtime

for setter in ("Ps4D3d9DeviceSetVertexShader",
               "Ps4D3d9DeviceSetPixelShader"):
    body = function(runtime, setter)
    assert "Ps4D3d9ShaderAddRef(Object)" in body
    assert "Ps4D3d9ShaderRelease(Previous)" in body
for setter in ("Ps4D3d9SetVertexShader",
               "Ps4D3d9SetPixelShader"):
    body = function(umd, setter)
    assert "InterlockedIncrement(&Shader->References)" in body
    assert "Ps4D3d9DestroyShader(Device, Previous)" in body

for setter in ("Ps4D3d9DeviceSetRenderTarget",
               "Ps4D3d9DeviceSetDepthStencil",
               "Ps4D3d9DeviceSetTexture",
               "Ps4D3d9DeviceSetStreamSource",
               "Ps4D3d9DeviceSetIndices"):
    body = function(runtime, setter)
    assert "Ps4D3d9ResourceBindAddRef(Resource)" in body
    assert "Ps4D3d9ResourceBindRelease(Previous)" in body

declaration_set = function(
    runtime, "Ps4D3d9DeviceSetVertexDeclaration"
)
assert "Ps4D3d9DeclarationBindAddRef(Object)" in declaration_set
assert "Ps4D3d9DeclarationBindRelease(Previous)" in declaration_set
assert "Ps4D3d9DeclarationBindRelease(Previous)" in function(
    runtime, "Ps4D3d9DeviceSetFVF"
)

render_target_data = function(
    runtime, "Ps4D3d9DeviceGetRenderTargetData"
)
assert render_target_data.index(
    "Ps4D3d9DeviceCopySurface("
) < render_target_data.index("Ps4D3d9Flush(Device->DriverDevice)")

shader = (root / "dll/directx/ps4d3d9/ps4d3d9_shader.c").read_text()
fixed_shaders = function(shader, "Ps4D3d9CreateFixedShaders")
assert "VertexRhwPlain" in fixed_shaders
assert "VertexRhwTextured" in fixed_shaders
assert "D3DSIO_RCP" in fixed_shaders
assert "D3DSP_REPLICATEALPHA" in fixed_shaders
upload_constants = function(umd, "Ps4D3d9UploadConstants")
assert "Device->VertexShader == NULL" in upload_constants
assert "Device->VertexConstants[0][0] = 2.0f / Width" in upload_constants
assert "Device->Viewport.MaxZ - Device->Viewport.MinZ" in upload_constants

initial_device = function(runtime, "Ps4D3d9CreateRuntimeDeviceObject")
assert "Ps4D3d9ResourceBindAddRef(SwapChain->BackBuffer)" in initial_device
assert initial_device.index(
    "Device->DriverDevice->Viewport = Device->Viewport"
) < initial_device.index(
    "Device->Funcs.pfnSetViewport("
)
assert "TeardownLock" in initial_device

resource_add = function(runtime, "Ps4D3d9ResourceAddRef")
resource_bind_add = function(runtime, "Ps4D3d9ResourceBindAddRef")
resource_release = function(runtime, "Ps4D3d9ResourceRelease")
assert "BindingReferences" in resource_bind_add
assert "BindingReferences" in resource_release
assert "OwnsDeviceReference" in resource_add
assert "OwnsDeviceReference" in resource_release

final_resources = function(
    runtime, "Ps4D3d9ReleaseRuntimeBoundResources"
)
for field in ("RenderTarget", "DepthStencil", "Textures",
              "Streams", "IndexBuffer", "VertexDeclaration"):
    assert field in final_resources
assert "Ps4D3d9ResourceBindRelease(Resource)" in final_resources
assert "Ps4D3d9DeclarationBindRelease(Declaration)" in final_resources
