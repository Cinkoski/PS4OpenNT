/*
 * PROJECT:     LiberNT Direct3D 9 Runtime
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     PS4 native D3D9 dispatch boundary
 */

#pragma once

#include <windef.h>
#include <winerror.h>
#include <d3d9.h>

#ifdef __cplusplus
extern "C" {
#endif

HRESULT d3d9_try_native_create(
    UINT SdkVersion,
    BOOL Extended,
    BOOL D3d9On12,
    IDirect3D9Ex **Out);

#ifdef __cplusplus
}
#endif
