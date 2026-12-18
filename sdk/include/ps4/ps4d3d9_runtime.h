/*
 * PROJECT:     LiberNT PlayStation 4 D3D9 Runtime Linkage
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Internal ABI between d3d9.dll dispatch and ps4d3d9.dll
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <d3d9.h>
#include <d3dkmthk.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS4_D3D9_RUNTIME_CREATE_VERSION 1u
#define PS4_D3D9_RUNTIME_CREATE_NAME "Ps4D3d9CreateRuntime"

typedef struct _PS4_D3D9_RUNTIME_CREATE_ARGS
{
    UINT Size;
    UINT AbiVersion;
    UINT SdkVersion;
    BOOL Extended;
    HMODULE UmdModule;
    D3DKMT_HANDLE hAdapter;
    LUID AdapterLuid;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    IDirect3D9Ex **Out;
} PS4_D3D9_RUNTIME_CREATE_ARGS;

typedef HRESULT (WINAPI *PFN_PS4_D3D9_CREATE_RUNTIME)(
    PS4_D3D9_RUNTIME_CREATE_ARGS *Args);

#ifdef __cplusplus
}
#endif
