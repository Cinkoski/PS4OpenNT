/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COBJMACROS

#include "common.h"

#include <d3d9.h>

static HRESULT CubeD3D9ReadPixels(
    IDirect3DDevice9 *Device,
    CUBE_RESULT *Result)
{
    IDirect3DSurface9 *Target = NULL, *Readback = NULL;
    D3DSURFACE_DESC Description;
    D3DLOCKED_RECT Locked;
    UINT X, Y;
    HRESULT Hr;

    Result->TotalSamples = 25;
    Hr = IDirect3DDevice9_GetBackBuffer(
        Device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &Target);
    if (FAILED(Hr))
        goto cleanup;
    Hr = IDirect3DSurface9_GetDesc(Target, &Description);
    if (FAILED(Hr))
        goto cleanup;
    Hr = IDirect3DDevice9_CreateOffscreenPlainSurface(
        Device,
        Description.Width,
        Description.Height,
        Description.Format,
        D3DPOOL_SYSTEMMEM,
        &Readback,
        NULL);
    if (FAILED(Hr))
        goto cleanup;
    Hr = IDirect3DDevice9_GetRenderTargetData(Device, Target, Readback);
    if (FAILED(Hr))
        goto cleanup;
    Hr = IDirect3DSurface9_LockRect(
        Readback, &Locked, NULL, D3DLOCK_READONLY);
    if (FAILED(Hr))
        goto cleanup;

    for (Y = 0; Y < 5; ++Y)
    {
        for (X = 0; X < 5; ++X)
        {
            const BYTE *Pixel = (const BYTE *)Locked.pBits +
                (SIZE_T)((Description.Height - 1) * (Y + 1) / 6) * Locked.Pitch +
                (SIZE_T)((Description.Width - 1) * (X + 1) / 6) * 4;
            DWORD Rgb = Pixel[0] | ((DWORD)Pixel[1] << 8) |
                        ((DWORD)Pixel[2] << 16);

            Result->NonBlackSamples += Rgb != 0;
        }
    }
    Hr = IDirect3DSurface9_UnlockRect(Readback);

cleanup:
    if (Readback != NULL)
        IDirect3DSurface9_Release(Readback);
    if (Target != NULL)
        IDirect3DSurface9_Release(Target);
    return Hr;
}

BOOL CubeD3D9(HWND Window, CUBE_RESULT *Result)
{
    D3DPRESENT_PARAMETERS Parameters;
    CUBE_LEGACY_VERTEX Vertices[CUBE_VERTEX_COUNT];
    IDirect3DDevice9 *Device = NULL;
    IDirect3D9 *Direct3D = NULL;
    DWORD Start, Elapsed;
    BOOL Sampled = FALSE, ScreenSampled = FALSE, Passed = FALSE;
    HRESULT Hr;

    Direct3D = Direct3DCreate9(D3D_SDK_VERSION);
    if (Direct3D == NULL)
        return CubeFail(Result, "create-d3d9", E_FAIL);

    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.BackBufferWidth = CUBE_WIDTH;
    Parameters.BackBufferHeight = CUBE_HEIGHT;
    Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    Parameters.BackBufferCount = 1;
    Parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Parameters.hDeviceWindow = Window;
    Parameters.Windowed = TRUE;
    Parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    Hr = IDirect3D9_CreateDevice(
        Direct3D,
        D3DADAPTER_DEFAULT,
        D3DDEVTYPE_HAL,
        Window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING,
        &Parameters,
        &Device);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-hal-device", Hr);
        goto cleanup;
    }

    IDirect3DDevice9_SetRenderState(Device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetFVF(
        Device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(
        Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(
        Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(
        Device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        CubeBuildLegacyVertices(Vertices, Elapsed);
        Hr = IDirect3DDevice9_Clear(
            Device, 0, NULL, D3DCLEAR_TARGET,
            D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
        if (FAILED(Hr))
        {
            CubeFail(Result, "clear", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice9_BeginScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "begin-scene", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice9_DrawPrimitiveUP(
            Device,
            D3DPT_TRIANGLELIST,
            CUBE_VERTEX_COUNT / 3,
            Vertices,
            sizeof(Vertices[0]));
        if (FAILED(Hr))
        {
            IDirect3DDevice9_EndScene(Device);
            CubeFail(Result, "draw", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice9_EndScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "end-scene", Hr);
            goto cleanup;
        }
        if (!Sampled)
        {
            Hr = CubeD3D9ReadPixels(Device, Result);
            if (FAILED(Hr))
            {
                CubeFail(Result, "readback", Hr);
                goto cleanup;
            }
            if (Result->NonBlackSamples == 0)
            {
                CubeFail(Result, "readback-empty", E_FAIL);
                goto cleanup;
            }
            Sampled = TRUE;
        }
        Hr = IDirect3DDevice9_Present(
            Device, NULL, NULL, NULL, NULL);
        if (FAILED(Hr))
        {
            CubeFail(Result, "present", Hr);
            goto cleanup;
        }
        ++Result->Frames;
        if (!ScreenSampled && Elapsed >= 1000)
        {
            if (!CubeVerifyScreen(Window, Result))
                goto cleanup;
            ScreenSampled = TRUE;
        }
    }
    Passed = Result->Stage == NULL;

cleanup:
    if (Device != NULL)
        IDirect3DDevice9_Release(Device);
    if (Direct3D != NULL)
        IDirect3D9_Release(Direct3D);
    return Passed;
}
