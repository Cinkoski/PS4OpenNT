/*
 * PROJECT:     LiberNT Direct3D 9 Runtime
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Select the registered PS4 native D3D9 UMD before WineD3D
 */

#include "d3d9_private.h"
#include "ps4d3d9_dispatch.h"
#include <d3dkmthk.h>
#include <ps4/ps4d3d9_runtime.h>

WINE_DEFAULT_DEBUG_CHANNEL(d3d9);

static const WCHAR *d3d9_basename(const WCHAR *Path)
{
    const WCHAR *Base = Path;
    const WCHAR *Cursor;

    for (Cursor = Path; Cursor != NULL && *Cursor; ++Cursor)
        if (*Cursor == L'\\' || *Cursor == L'/')
            Base = Cursor + 1;
    return Base;
}

static HRESULT
d3d9_native_load(
    const WCHAR *Path,
    PS4_D3D9_RUNTIME_CREATE_ARGS *Args,
    HMODULE *ModuleOut,
    PFN_PS4_D3D9_CREATE_RUNTIME *FactoryOut)
{
    DWORD Flags = 0;
    HMODULE Module;
    PFN_PS4_D3D9_CREATE_RUNTIME Factory;

    if (Path == NULL || Args == NULL || ModuleOut == NULL ||
        FactoryOut == NULL)
        return E_INVALIDARG;
    if ((Path[0] == L'\\' && Path[1] == L'\\') ||
        (Path[0] != 0 && Path[1] == L':' && Path[2] == L'\\'))
        Flags = LOAD_WITH_ALTERED_SEARCH_PATH;
    Module = LoadLibraryExW(Path, NULL, Flags);
    if (Module == NULL)
        return HRESULT_FROM_WIN32(GetLastError());
    Factory = (PFN_PS4_D3D9_CREATE_RUNTIME)
        GetProcAddress(Module, PS4_D3D9_RUNTIME_CREATE_NAME);
    if (Factory == NULL)
    {
        FreeLibrary(Module);
        return E_NOINTERFACE;
    }
    Args->UmdModule = Module;
    *ModuleOut = Module;
    *FactoryOut = Factory;
    return S_OK;
}

HRESULT
d3d9_try_native_create(
    UINT SdkVersion,
    BOOL Extended,
    BOOL D3d9On12,
    IDirect3D9Ex **Out)
{
    D3DKMT_OPENADAPTERFROMHDC Open = {0};
    D3DKMT_QUERYADAPTERINFO Query = {0};
    D3DKMT_UMDFILENAMEINFO Name = {0};
    D3DKMT_QUERY_DEVICE_IDS DeviceIds = {0};
    D3DKMT_CLOSEADAPTER Close = {0};
    PS4_D3D9_RUNTIME_CREATE_ARGS Args = {0};
    PFN_PS4_D3D9_CREATE_RUNTIME Factory = NULL;
    HMODULE Module = NULL;
    HDC Dc;
    NTSTATUS Status;
    HRESULT Hr;
    BOOL IsPs4Adapter = FALSE;

    if (Out == NULL)
        return E_POINTER;
    *Out = NULL;
    if (D3d9On12)
        return S_FALSE;

    Dc = GetDC(NULL);
    if (Dc == NULL)
        return S_FALSE;
    Open.hDc = Dc;
    Status = D3DKMTOpenAdapterFromHdc(&Open);
    ReleaseDC(NULL, Dc);
    if (Status < 0 || Open.hAdapter == 0)
        return S_FALSE;
    Close.hAdapter = Open.hAdapter;

    Query.hAdapter = Open.hAdapter;
    Query.Type = KMTQAITYPE_PHYSICALADAPTERDEVICEIDS;
    Query.pPrivateDriverData = &DeviceIds;
    Query.PrivateDriverDataSize = sizeof(DeviceIds);
    Status = D3DKMTQueryAdapterInfo(&Query);
    IsPs4Adapter = Status >= 0 &&
        DeviceIds.DeviceIds.VendorID == 0x1002u &&
        (DeviceIds.DeviceIds.DeviceID == 0x9923u ||
         DeviceIds.DeviceIds.DeviceID == 0x9924u);

    Name.Version = KMTUMDVERSION_DX9;
    ZeroMemory(&Query, sizeof(Query));
    Query.hAdapter = Open.hAdapter;
    Query.Type = KMTQAITYPE_UMDRIVERNAME;
    Query.pPrivateDriverData = &Name;
    Query.PrivateDriverDataSize = sizeof(Name);
    Status = D3DKMTQueryAdapterInfo(&Query);
    if (Status < 0 || Name.UmdFileName[0] == 0)
    {
        D3DKMTCloseAdapter(&Close);
        return IsPs4Adapter ? D3DERR_NOTAVAILABLE : S_FALSE;
    }
    Name.UmdFileName[ARRAY_SIZE(Name.UmdFileName) - 1] = 0;
    if (_wcsicmp(d3d9_basename(Name.UmdFileName), L"ps4d3d9.dll") != 0)
    {
        D3DKMTCloseAdapter(&Close);
        return IsPs4Adapter ? D3DERR_NOTAVAILABLE : S_FALSE;
    }

    Args.Size = sizeof(Args);
    Args.AbiVersion = PS4_D3D9_RUNTIME_CREATE_VERSION;
    Args.SdkVersion = SdkVersion;
    Args.Extended = Extended;
    Args.hAdapter = Open.hAdapter;
    Args.AdapterLuid = Open.AdapterLuid;
    Args.VidPnSourceId = Open.VidPnSourceId;
    Args.Out = Out;
    Hr = d3d9_native_load(Name.UmdFileName, &Args, &Module, &Factory);
    if (FAILED(Hr))
    {
        WARN("Registered PS4 D3D9 UMD %s could not load: %#lx.\n",
             debugstr_w(Name.UmdFileName), Hr);
        D3DKMTCloseAdapter(&Close);
        return D3DERR_NOTAVAILABLE;
    }

    Hr = Factory(&Args);
    if (FAILED(Hr) || *Out == NULL)
    {
        WARN("Registered PS4 D3D9 UMD %s rejected native creation: %#lx.\n",
             debugstr_w(Name.UmdFileName), Hr);
        if (Module != NULL)
            FreeLibrary(Module);
        D3DKMTCloseAdapter(&Close);
        return FAILED(Hr) ? Hr : D3DERR_NOTAVAILABLE;
    }
    TRACE("Selected native PS4 D3D9 UMD %s for adapter %p.\n",
          debugstr_w(Name.UmdFileName), (void *)(ULONG_PTR)Open.hAdapter);
    return S_OK;
}
