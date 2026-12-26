/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COBJMACROS

#include "common.h"

#include <d3d8.h>

static HRESULT CubeD3D8ReadPixels(
    IDirect3DDevice8 *Device,
    CUBE_RESULT *Result)
{
    IDirect3DSurface8 *BackBuffer = NULL;
    D3DSURFACE_DESC Description;
    D3DLOCKED_RECT Locked;
    UINT X, Y;
    HRESULT Hr;

    Hr = IDirect3DDevice8_GetBackBuffer(
        Device, 0, D3DBACKBUFFER_TYPE_MONO, &BackBuffer);
    if (FAILED(Hr))
        return Hr;
    Hr = IDirect3DSurface8_GetDesc(BackBuffer, &Description);
    if (SUCCEEDED(Hr))
    {
        Hr = IDirect3DSurface8_LockRect(
            BackBuffer, &Locked, NULL, D3DLOCK_READONLY);
    }
    if (SUCCEEDED(Hr))
    {
        Result->TotalSamples = 25;
        for (Y = 0; Y < 5; ++Y)
        {
            for (X = 0; X < 5; ++X)
            {
                const BYTE *Pixel = (const BYTE *)Locked.pBits +
                    (SIZE_T)((Description.Height - 1) * (Y + 1) / 6) *
                    Locked.Pitch +
                    (SIZE_T)((Description.Width - 1) * (X + 1) / 6) * 4;
                DWORD Rgb = Pixel[0] | ((DWORD)Pixel[1] << 8) |
                            ((DWORD)Pixel[2] << 16);

                Result->NonBlackSamples += Rgb != 0;
            }
        }
        {
            HRESULT Unlock = IDirect3DSurface8_UnlockRect(BackBuffer);

            if (SUCCEEDED(Hr))
                Hr = Unlock;
        }
    }
    IDirect3DSurface8_Release(BackBuffer);
    return Hr;
}

BOOL CubeD3D8(HWND Window, CUBE_RESULT *Result)
{
    D3DPRESENT_PARAMETERS Parameters;
    CUBE_LEGACY_VERTEX Vertices[CUBE_VERTEX_COUNT];
    IDirect3DDevice8 *Device = NULL;
    IDirect3D8 *Direct3D = NULL;
    DWORD Start, Elapsed;
    BOOL Sampled = FALSE, ScreenSampled = FALSE, Passed = FALSE;
    HRESULT Hr;

    Direct3D = Direct3DCreate8(D3D_SDK_VERSION);
    if (Direct3D == NULL)
        return CubeFail(Result, "create-d3d8", E_FAIL);

    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.BackBufferWidth = CUBE_WIDTH;
    Parameters.BackBufferHeight = CUBE_HEIGHT;
    Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    Parameters.BackBufferCount = 1;
    Parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Parameters.hDeviceWindow = Window;
    Parameters.Windowed = TRUE;
    Parameters.Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    Parameters.FullScreen_PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    Hr = IDirect3D8_CreateDevice(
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

    IDirect3DDevice8_SetRenderState(Device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice8_SetRenderState(Device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice8_SetRenderState(Device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice8_SetVertexShader(
        Device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    IDirect3DDevice8_SetTextureStageState(
        Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(
        Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice8_SetTextureStageState(
        Device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        CubeBuildLegacyVertices(Vertices, Elapsed);
        Hr = IDirect3DDevice8_Clear(
            Device, 0, NULL, D3DCLEAR_TARGET,
            D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
        if (FAILED(Hr))
        {
            CubeFail(Result, "clear", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice8_BeginScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "begin-scene", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice8_DrawPrimitiveUP(
            Device,
            D3DPT_TRIANGLELIST,
            CUBE_VERTEX_COUNT / 3,
            Vertices,
            sizeof(Vertices[0]));
        if (FAILED(Hr))
        {
            IDirect3DDevice8_EndScene(Device);
            CubeFail(Result, "draw", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice8_EndScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "end-scene", Hr);
            goto cleanup;
        }
        if (!Sampled)
        {
            Hr = CubeD3D8ReadPixels(Device, Result);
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
        Hr = IDirect3DDevice8_Present(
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
        IDirect3DDevice8_Release(Device);
    if (Direct3D != NULL)
        IDirect3D8_Release(Direct3D);
    return Passed;
}
