/*
 * PROJECT:         ReactX Diagnosis Application
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            base/applications/dxdiag/d3dtest9.c
 * PURPOSE:         ReactX Direct3D 9 tests
 * PROGRAMMERS:     Gregor Gullwi <gbrunmar (dot) ros (at) gmail (dot) com>
 */

#include "precomp.h"

#include <d3d9.h>

typedef enum
{
    D3D9_PROBE_CLEAR,
    D3D9_PROBE_SCENE,
    D3D9_PROBE_DIFFUSE,
} D3D9_PROBE_SAMPLE;

static const DWORD ProbeDiffuseColors[] = {0xffff0000, 0xff00ff00, 0xff0000ff};

static UINT D3D9ProbeDiffuseX(UINT Width, UINT Index)
{
    return Width * (2 * Index + 1) / (2 * ARRAYSIZE(ProbeDiffuseColors));
}

static BOOL D3D9DrawFrame(IDirect3DDevice9 *Device, D3DTEST_VERTEX *Vertices,
                          UINT Count, PD3DTEST_RESULT Result)
{
    HRESULT hr, EndHr;

    hr = IDirect3DDevice9_Clear(Device, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "clear", hr);
    hr = IDirect3DDevice9_BeginScene(Device);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "begin-scene", hr);
    hr = IDirect3DDevice9_DrawPrimitiveUP(Device, D3DPT_TRIANGLELIST, Count / 3, Vertices, sizeof(Vertices[0]));
    EndHr = IDirect3DDevice9_EndScene(Device);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "draw", hr);
    if (FAILED(EndHr))
        return D3DTestFail(Result, "D3D9", "end-scene", EndHr);
    return TRUE;
}

static HRESULT D3D9ReadProbePixels(IDirect3DDevice9 *Device, D3D9_PROBE_SAMPLE Sample, D3D9_PROBE *Probe)
{
    IDirect3DSurface9 *Target = NULL, *Readback = NULL;
    const DWORD *MiddleRow;
    D3DSURFACE_DESC Desc;
    D3DLOCKED_RECT Lock;
    HRESULT hr;
    UINT X, Y;

    hr = IDirect3DDevice9_GetRenderTarget(Device, 0, &Target);
    if (FAILED(hr))
        goto cleanup;
    hr = IDirect3DSurface9_GetDesc(Target, &Desc);
    if (FAILED(hr))
        goto cleanup;
    if (Desc.Format != D3DFMT_X8R8G8B8 && Desc.Format != D3DFMT_A8R8G8B8)
    {
        hr = D3DERR_NOTAVAILABLE;
        goto cleanup;
    }
    hr = IDirect3DDevice9_CreateOffscreenPlainSurface(Device, Desc.Width, Desc.Height,
            Desc.Format, D3DPOOL_SYSTEMMEM, &Readback, NULL);
    if (FAILED(hr))
        goto cleanup;
    hr = IDirect3DDevice9_GetRenderTargetData(Device, Target, Readback);
    if (FAILED(hr))
        goto cleanup;
    hr = IDirect3DSurface9_LockRect(Readback, &Lock, NULL, D3DLOCK_READONLY);
    if (FAILED(hr))
        goto cleanup;

    MiddleRow = (const DWORD *)((const BYTE *)Lock.pBits + (INT_PTR)(Desc.Height / 2) * Lock.Pitch);
    if (Sample == D3D9_PROBE_CLEAR)
    {
        Probe->ControlRgb = *(const DWORD *)Lock.pBits & 0x00ffffff;
    }
    else if (Sample == D3D9_PROBE_DIFFUSE)
    {
        for (X = 0; X < ARRAYSIZE(Probe->DiffuseRgb); ++X)
            Probe->DiffuseRgb[X] = MiddleRow[D3D9ProbeDiffuseX(Desc.Width, X)] & 0x00ffffff;
    }
    else
    {
        Probe->CornerRgb = *(const DWORD *)Lock.pBits & 0x00ffffff;
        /* At elapsed time zero, both vertical strokes cross the middle row. */
        Probe->SceneLeftRgb = MiddleRow[Desc.Width * 3 / 10] & 0x00ffffff;
        Probe->SceneRightRgb = MiddleRow[Desc.Width * 7 / 10] & 0x00ffffff;
        for (Y = 0; Y < Desc.Height; ++Y)
        {
            const DWORD *Row = (const DWORD *)((const BYTE *)Lock.pBits + (INT_PTR)Y * Lock.Pitch);
            for (X = 0; X < Desc.Width; ++X)
            {
                DWORD Rgb = Row[X] & 0x00ffffff;
                DWORD Blue = Rgb & 0xff;

                Probe->NonBlackPixels += Rgb != 0;
                Probe->BluePixels += Blue > (Rgb >> 16) && Blue > ((Rgb >> 8) & 0xff);
            }
        }
    }
    hr = IDirect3DSurface9_UnlockRect(Readback);

cleanup:
    if (Readback)
        IDirect3DSurface9_Release(Readback);
    if (Target)
        IDirect3DSurface9_Release(Target);
    return hr;
}

static BOOL D3D9ProbeFrame(IDirect3DDevice9 *Device, D3DTEST_VERTEX *Vertices,
                           const D3DPRESENT_PARAMETERS *Params, PD3DTEST_RESULT Result)
{
    const DWORD Control = 0x369358;
    D3D9_PROBE *Probe = Result->D3D9Probe;
    FLOAT HalfWidth = Params->BackBufferWidth / 8.0f;
    FLOAT Top = Params->BackBufferHeight / 4.0f;
    UINT Count, I;
    HRESULT hr;

    hr = IDirect3DDevice9_Clear(Device, 0, NULL, D3DCLEAR_TARGET, 0xff000000 | Control, 1.0f, 0);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "probe-control-clear", hr);
    hr = D3D9ReadProbePixels(Device, D3D9_PROBE_CLEAR, Probe);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "probe-control-readback", hr);
    if (Probe->ControlRgb != Control)
        return D3DTestFail(Result, "D3D9", "probe-control-color", E_FAIL);

    Count = D3DTestBuildScene(Vertices, 0, Params->BackBufferWidth, Params->BackBufferHeight, Result);
    if (!D3D9DrawFrame(Device, Vertices, Count, Result))
        return FALSE;
    hr = D3D9ReadProbePixels(Device, D3D9_PROBE_SCENE, Probe);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "probe-scene-readback", hr);

    for (I = 0; I < ARRAYSIZE(ProbeDiffuseColors); ++I)
    {
        FLOAT X = D3D9ProbeDiffuseX(Params->BackBufferWidth, I);
        DWORD Color = ProbeDiffuseColors[I];
        Vertices[3 * I] = (D3DTEST_VERTEX){X - HalfWidth, Top, 0.0f, 1.0f, Color};
        Vertices[3 * I + 1] = (D3DTEST_VERTEX){X + HalfWidth, Top, 0.0f, 1.0f, Color};
        Vertices[3 * I + 2] = (D3DTEST_VERTEX){X, 3 * Top, 0.0f, 1.0f, Color};
    }
    if (!D3D9DrawFrame(Device, Vertices, ARRAYSIZE(ProbeDiffuseColors) * 3, Result))
        return FALSE;
    hr = D3D9ReadProbePixels(Device, D3D9_PROBE_DIFFUSE, Probe);
    if (FAILED(hr))
        return D3DTestFail(Result, "D3D9", "probe-diffuse-readback", hr);
    for (I = 0; I < ARRAYSIZE(ProbeDiffuseColors); ++I)
    {
        if (Probe->DiffuseRgb[I] != (ProbeDiffuseColors[I] & 0x00ffffff))
            return D3DTestFail(Result, "D3D9", "probe-diffuse-color", E_FAIL);
    }
    if (Probe->CornerRgb != 0)
        return D3DTestFail(Result, "D3D9", "probe-scene-background", E_FAIL);
    if (Probe->BluePixels == 0)
        return D3DTestFail(Result, "D3D9", "probe-scene-no-mark", E_FAIL);
    return TRUE;
}

BOOL D3D9Test(GUID *lpDevice, HWND hWnd, BOOL BootMode, PD3DTEST_RESULT Result)
{
    D3DPRESENT_PARAMETERS PresentParameters;
    D3DTEST_VERTEX Vertices[D3DTEST_MAX_VERTEX_COUNT];
    IDirect3DDevice9 *Device = NULL;
    IDirect3D9 *Direct3D = NULL;
    RECT ClientRect;
    DWORD Start, Elapsed;
    UINT Count;
    BOOL Passed = FALSE;
    HRESULT hr;

    UNREFERENCED_PARAMETER(lpDevice);
    UNREFERENCED_PARAMETER(BootMode);

    if (!(Direct3D = Direct3DCreate9(D3D_SDK_VERSION)))
    {
        D3DTestFail(Result, "D3D9", "create-d3d9", E_FAIL);
        goto cleanup;
    }

    ZeroMemory(&PresentParameters, sizeof(PresentParameters));
    GetClientRect(hWnd, &ClientRect);
    PresentParameters.BackBufferWidth = ClientRect.right - ClientRect.left;
    PresentParameters.BackBufferHeight = ClientRect.bottom - ClientRect.top;
    PresentParameters.BackBufferFormat = D3DFMT_UNKNOWN;
    PresentParameters.BackBufferCount = 1;
    PresentParameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    PresentParameters.hDeviceWindow = hWnd;
    PresentParameters.Windowed = TRUE;
    PresentParameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    hr = IDirect3D9_CreateDevice(Direct3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hWnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &PresentParameters, &Device);
    if (FAILED(hr))
    {
        D3DTestFail(Result, "D3D9", "create-device", hr);
        goto cleanup;
    }

    IDirect3DDevice9_SetRenderState(Device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetFVF(Device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);

    IDirect3DDevice9_SetTextureStageState(Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetTextureStageState(Device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);

    Start = GetTickCount();
    while (D3DTestContinue(Result, Start, &Elapsed))
    {
        Count = D3DTestBuildScene(Vertices, Elapsed, PresentParameters.BackBufferWidth, PresentParameters.BackBufferHeight, Result);
        if (!D3D9DrawFrame(Device, Vertices, Count, Result))
            goto cleanup;
        if (FAILED(hr = IDirect3DDevice9_Present(Device, NULL, NULL, NULL, NULL)))
        {
            D3DTestFail(Result, "D3D9", "present", hr);
            goto cleanup;
        }
        Result->Frames++;
    }
    Passed = !Result->Stage;
    if (Passed && Result->D3D9Probe)
        Passed = D3D9ProbeFrame(Device, Vertices, &PresentParameters, Result);

cleanup:
    if (Result->D3D9Probe)
    {
        D3D9_PROBE *Probe = Result->D3D9Probe;
        HMODULE Icd = GetModuleHandleW(L"ps4ogl.dll");
        DWORD Length = Icd ? GetModuleFileNameW(Icd, Probe->IcdPath, ARRAYSIZE(Probe->IcdPath)) : 0;
        if (Length == 0 || Length >= ARRAYSIZE(Probe->IcdPath))
            StringCchCopyW(Probe->IcdPath, ARRAYSIZE(Probe->IcdPath),
                          Icd ? L"<path-unavailable>" : L"<not-loaded>");
    }
    if (Device)
        IDirect3DDevice9_Release(Device);
    if (Direct3D)
        IDirect3D9_Release(Direct3D);
    return Passed;
}
