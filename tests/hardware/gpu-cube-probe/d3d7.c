/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COBJMACROS

#include "common.h"

#include <ddraw.h>
#include <initguid.h>
#include <d3d.h>

static HRESULT CubeD3D7ReadPixels(
    IDirectDrawSurface7 *Target,
    CUBE_RESULT *Result)
{
    DDSURFACEDESC2 Description;
    UINT X, Y, Bytes, I;
    DWORD RgbMask;
    HRESULT Hr;

    ZeroMemory(&Description, sizeof(Description));
    Description.dwSize = sizeof(Description);
    Hr = IDirectDrawSurface7_Lock(
        Target, NULL, &Description,
        DDLOCK_READONLY | DDLOCK_WAIT, NULL);
    if (FAILED(Hr))
        return Hr;
    Bytes = Description.ddpfPixelFormat.dwRGBBitCount / 8;
    RgbMask = Description.ddpfPixelFormat.dwRBitMask |
              Description.ddpfPixelFormat.dwGBitMask |
              Description.ddpfPixelFormat.dwBBitMask;
    Result->TotalSamples = 25;
    if (Bytes >= 2 && Bytes <= 4 && RgbMask != 0)
    {
        for (Y = 0; Y < 5; ++Y)
        {
            for (X = 0; X < 5; ++X)
            {
                const BYTE *Pixel = (const BYTE *)Description.lpSurface +
                    (SIZE_T)((Description.dwHeight - 1) * (Y + 1) / 6) *
                    Description.lPitch +
                    (SIZE_T)((Description.dwWidth - 1) * (X + 1) / 6) *
                    Bytes;
                DWORD Value = 0;

                for (I = 0; I < Bytes; ++I)
                    Value |= (DWORD)Pixel[I] << (I * 8);
                Result->NonBlackSamples += (Value & RgbMask) != 0;
            }
        }
    }
    else
    {
        Hr = E_FAIL;
    }
    {
        HRESULT Unlock = IDirectDrawSurface7_Unlock(Target, NULL);

        if (SUCCEEDED(Hr))
            Hr = Unlock;
    }
    return Hr;
}

BOOL CubeD3D7(HWND Window, CUBE_RESULT *Result)
{
    CUBE_LEGACY_VERTEX Vertices[CUBE_VERTEX_COUNT];
    IDirect3DDevice7 *Device = NULL;
    IDirectDrawSurface7 *Primary = NULL, *Target = NULL;
    IDirectDrawClipper *Clipper = NULL;
    IDirectDraw7 *DirectDraw = NULL;
    IDirect3D7 *Direct3D = NULL;
    DDSURFACEDESC2 Surface;
    D3DVIEWPORT7 Viewport;
    RECT Client, Screen;
    DWORD Start, Elapsed;
    BOOL Sampled = FALSE, ScreenSampled = FALSE, Passed = FALSE;
    HRESULT Hr;

    Hr = DirectDrawCreateEx(NULL, (void **)&DirectDraw, &IID_IDirectDraw7, NULL);
    if (FAILED(Hr))
        return CubeFail(Result, "create-ddraw", Hr);
    Hr = IDirectDraw7_SetCooperativeLevel(DirectDraw, Window, DDSCL_NORMAL);
    if (FAILED(Hr))
    {
        CubeFail(Result, "set-cooperative-level", Hr);
        goto cleanup;
    }
    Hr = IDirectDraw7_QueryInterface(
        DirectDraw, &IID_IDirect3D7, (void **)&Direct3D);
    if (FAILED(Hr))
    {
        CubeFail(Result, "query-d3d7", Hr);
        goto cleanup;
    }

    ZeroMemory(&Surface, sizeof(Surface));
    Surface.dwSize = sizeof(Surface);
    Surface.dwFlags = DDSD_CAPS;
    Surface.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    Hr = IDirectDraw7_CreateSurface(
        DirectDraw, &Surface, &Primary, NULL);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-primary", Hr);
        goto cleanup;
    }
    Hr = IDirectDraw7_CreateClipper(DirectDraw, 0, &Clipper, NULL);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-clipper", Hr);
        goto cleanup;
    }
    Hr = IDirectDrawClipper_SetHWnd(Clipper, 0, Window);
    if (FAILED(Hr))
    {
        CubeFail(Result, "set-clipper-window", Hr);
        goto cleanup;
    }
    Hr = IDirectDrawSurface7_SetClipper(Primary, Clipper);
    if (FAILED(Hr))
    {
        CubeFail(Result, "set-primary-clipper", Hr);
        goto cleanup;
    }

    ZeroMemory(&Surface, sizeof(Surface));
    Surface.dwSize = sizeof(Surface);
    Surface.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    Surface.dwWidth = CUBE_WIDTH;
    Surface.dwHeight = CUBE_HEIGHT;
    Surface.ddsCaps.dwCaps = DDSCAPS_3DDEVICE | DDSCAPS_OFFSCREENPLAIN;
    Hr = IDirectDraw7_CreateSurface(
        DirectDraw, &Surface, &Target, NULL);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-3d-target", Hr);
        goto cleanup;
    }
    Hr = IDirect3D7_CreateDevice(
        Direct3D, &IID_IDirect3DHALDevice, Target, &Device);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-hal-device", Hr);
        goto cleanup;
    }

    ZeroMemory(&Viewport, sizeof(Viewport));
    Viewport.dwWidth = CUBE_WIDTH;
    Viewport.dwHeight = CUBE_HEIGHT;
    Viewport.dvMaxZ = 1.0f;
    Hr = IDirect3DDevice7_SetViewport(Device, &Viewport);
    if (FAILED(Hr))
    {
        CubeFail(Result, "set-viewport", Hr);
        goto cleanup;
    }
    IDirect3DDevice7_SetRenderState(
        Device, D3DRENDERSTATE_LIGHTING, FALSE);
    IDirect3DDevice7_SetRenderState(
        Device, D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice7_SetRenderState(
        Device, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice7_SetTextureStageState(
        Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice7_SetTextureStageState(
        Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice7_SetTextureStageState(
        Device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        CubeBuildLegacyVertices(Vertices, Elapsed);
        Hr = IDirect3DDevice7_Clear(
            Device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1.0f, 0);
        if (FAILED(Hr))
        {
            CubeFail(Result, "clear", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice7_BeginScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "begin-scene", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice7_DrawPrimitive(
            Device, D3DPT_TRIANGLELIST,
            D3DFVF_XYZRHW | D3DFVF_DIFFUSE,
            Vertices, CUBE_VERTEX_COUNT, 0);
        if (FAILED(Hr))
        {
            IDirect3DDevice7_EndScene(Device);
            CubeFail(Result, "draw", Hr);
            goto cleanup;
        }
        Hr = IDirect3DDevice7_EndScene(Device);
        if (FAILED(Hr))
        {
            CubeFail(Result, "end-scene", Hr);
            goto cleanup;
        }
        if (!Sampled)
        {
            Hr = CubeD3D7ReadPixels(Target, Result);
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

        GetClientRect(Window, &Client);
        Screen = Client;
        MapWindowPoints(Window, NULL, (POINT *)&Screen, 2);
        Hr = IDirectDrawSurface7_Blt(
            Primary, &Screen, Target, NULL, DDBLT_WAIT, NULL);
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
        IDirect3DDevice7_Release(Device);
    if (Target != NULL)
        IDirectDrawSurface7_Release(Target);
    if (Primary != NULL)
        IDirectDrawSurface7_Release(Primary);
    if (Clipper != NULL)
        IDirectDrawClipper_Release(Clipper);
    if (Direct3D != NULL)
        IDirect3D7_Release(Direct3D);
    if (DirectDraw != NULL)
        IDirectDraw7_Release(DirectDraw);
    return Passed;
}
