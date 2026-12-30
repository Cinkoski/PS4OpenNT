/*
 * PROJECT:     PS4OpenNT Direct3D 9 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Draws that differ only in state or data between two submissions
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdarg.h>
#include <stdio.h>

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

#define SIZE 32
#define CLEAR 0x404040UL
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

typedef struct { float x, y, z, w; D3DCOLOR Color; } VERTEX;
typedef struct { float x, y, z; D3DCOLOR Color; } WORLD_VERTEX;
typedef IDirect3D9 *(WINAPI *CREATE9)(UINT);

typedef struct
{
    IDirect3DDevice9 *Device;
    IDirect3DSurface9 *Target;
    IDirect3DSurface9 *Readback;
    IDirect3DVertexBuffer9 *Buffer;
    DWORD Expected[SIZE][SIZE];
} TEST;

static HANDLE Log = INVALID_HANDLE_VALUE;

static void Print(const char *Format, ...)
{
    char Line[512];
    va_list Args;
    DWORD Written;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Line, sizeof(Line) - 2, Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Line) - 2)
        Length = sizeof(Line) - 2;
    Line[Length++] = '\r';
    Line[Length++] = '\n';
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Line, Length, &Written, NULL);
    if (Log != INVALID_HANDLE_VALUE)
        WriteFile(Log, Line, Length, &Written, NULL);
}

/* Two triangles that cover the pixels from (x, y) up to (x + w, y + h). The quarter
 * of a pixel keeps the edges off the pixel centers of both Direct3D 9 and 10. */
static void Quad(VERTEX *V, int x, int y, int w, int h, DWORD Color)
{
    static const BYTE Corner[6] = {0, 1, 2, 2, 1, 3};
    int i;

    for (i = 0; i < 6; ++i)
    {
        V[i].x = (float)(x + (Corner[i] & 1) * w) - 0.25f;
        V[i].y = (float)(y + (Corner[i] >> 1) * h) - 0.25f;
        V[i].z = 0.5f;
        V[i].w = 1.0f;
        V[i].Color = 0xff000000UL | Color;
    }
}

static void Expect(TEST *T, int x, int y, int w, int h, DWORD Color)
{
    int i, j;

    for (j = y; j < y + h; ++j)
        for (i = x; i < x + w; ++i)
            T->Expected[j][i] = Color;
}

static HRESULT Fill(TEST *T, const void *Data, UINT Bytes)
{
    void *Mapped;
    HRESULT Hr = IDirect3DVertexBuffer9_Lock(T->Buffer, 0, 0, &Mapped, 0);

    if (FAILED(Hr))
        return Hr;
    memcpy(Mapped, Data, Bytes);
    return IDirect3DVertexBuffer9_Unlock(T->Buffer);
}

static HRESULT SetViewport(TEST *T, DWORD x, DWORD y, DWORD w, DWORD h)
{
    const D3DVIEWPORT9 Viewport = {x, y, w, h, 0.0f, 1.0f};

    return IDirect3DDevice9_SetViewport(T->Device, &Viewport);
}

/* The driver passes the viewport to the vertex shader in its constants. */
static HRESULT DrawCells(TEST *T, int Cell)
{
    VERTEX Vertices[(SIZE / 4) * (SIZE / 4) * 6];
    const int Side = SIZE / Cell, Count = Side * Side;
    HRESULT Hr;
    int i;

    for (i = 0; i < Count; ++i)
    {
        const DWORD Color = 0x102030UL + (DWORD)i * 0x010203UL;
        Quad(&Vertices[i * 6], i % Side * Cell, i / Side * Cell, Cell, Cell, Color);
        Expect(T, i % Side * Cell, i / Side * Cell, Cell, Cell, Color);
    }
    Hr = Fill(T, Vertices, (UINT)Count * 6 * sizeof(VERTEX));
    for (i = 0; i < Count && SUCCEEDED(Hr); ++i)
    {
        Hr = SetViewport(T, i % Side * Cell, i / Side * Cell, Cell, Cell);
        if (SUCCEEDED(Hr))
            Hr = IDirect3DDevice9_DrawPrimitive(T->Device, D3DPT_TRIANGLELIST, i * 6, 2);
    }
    return Hr;
}

static HRESULT TwoViewports(TEST *T)
{
    return DrawCells(T, SIZE / 2);
}

static HRESULT ManyViewports(TEST *T)
{
    return DrawCells(T, 4);
}

static HRESULT TwoTransforms(TEST *T)
{
    static const WORLD_VERTEX Vertices[6] =
    {
        {-0.5f, 1.0f, 0.5f, 0xff2060a0}, {0.5f, 1.0f, 0.5f, 0xff2060a0}, {-0.5f, -1.0f, 0.5f, 0xff2060a0},
        {-0.5f, -1.0f, 0.5f, 0xff2060a0}, {0.5f, 1.0f, 0.5f, 0xff2060a0}, {0.5f, -1.0f, 0.5f, 0xff2060a0},
    };
    D3DMATRIX World;
    HRESULT Hr;
    int i;

    /* Eight pixels wide each, with a gap of eight pixels. */
    Expect(T, 0, 0, 8, SIZE, 0x2060a0);
    Expect(T, 16, 0, 8, SIZE, 0x2060a0);
    Hr = Fill(T, Vertices, sizeof(Vertices));
    if (SUCCEEDED(Hr))
        Hr = IDirect3DDevice9_SetFVF(T->Device, D3DFVF_XYZ | D3DFVF_DIFFUSE);
    if (SUCCEEDED(Hr))
        Hr = IDirect3DDevice9_SetStreamSource(T->Device, 0, T->Buffer, 0, sizeof(WORLD_VERTEX));
    memset(&World, 0, sizeof(World));
    World._11 = 0.5f;
    World._22 = World._33 = World._44 = 1.0f;
    for (i = 0; i < 2 && SUCCEEDED(Hr); ++i)
    {
        /* A quarter of a pixel up and left, as in Quad. */
        World._41 = -0.75f + i - 0.5f / SIZE;
        World._42 = 0.5f / SIZE;
        Hr = IDirect3DDevice9_SetTransform(T->Device, D3DTS_WORLD, &World);
        if (SUCCEEDED(Hr))
            Hr = IDirect3DDevice9_DrawPrimitive(T->Device, D3DPT_TRIANGLELIST, 0, 2);
    }
    return Hr;
}

/* The second lock must not change what the first draw reads. */
static HRESULT LockBetweenDraws(TEST *T)
{
    VERTEX Vertices[6];
    HRESULT Hr = S_OK;
    int i;

    for (i = 0; i < 2 && SUCCEEDED(Hr); ++i)
    {
        const DWORD Color = i ? 0xc08040UL : 0x4080c0UL;
        Quad(Vertices, i * SIZE / 2, 0, SIZE / 2, SIZE, Color);
        Expect(T, i * SIZE / 2, 0, SIZE / 2, SIZE, Color);
        Hr = Fill(T, Vertices, sizeof(Vertices));
        if (SUCCEEDED(Hr))
            Hr = IDirect3DDevice9_DrawPrimitive(T->Device, D3DPT_TRIANGLELIST, 0, 2);
    }
    return Hr;
}

static HRESULT Prepare(TEST *T)
{
    static const D3DMATRIX Identity = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    HRESULT Hr;

    Expect(T, 0, 0, SIZE, SIZE, CLEAR);
    if (FAILED(Hr = IDirect3DDevice9_SetRenderTarget(T->Device, 0, T->Target)) ||
        FAILED(Hr = SetViewport(T, 0, 0, SIZE, SIZE)) ||
        FAILED(Hr = IDirect3DDevice9_SetRenderState(T->Device, D3DRS_LIGHTING, FALSE)) ||
        FAILED(Hr = IDirect3DDevice9_SetRenderState(T->Device, D3DRS_ZENABLE, D3DZB_FALSE)) ||
        FAILED(Hr = IDirect3DDevice9_SetRenderState(T->Device, D3DRS_CULLMODE, D3DCULL_NONE)) ||
        FAILED(Hr = IDirect3DDevice9_SetTextureStageState(T->Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1)) ||
        FAILED(Hr = IDirect3DDevice9_SetTextureStageState(T->Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE)) ||
        FAILED(Hr = IDirect3DDevice9_SetTextureStageState(T->Device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE)) ||
        FAILED(Hr = IDirect3DDevice9_SetTransform(T->Device, D3DTS_WORLD, &Identity)) ||
        FAILED(Hr = IDirect3DDevice9_SetTransform(T->Device, D3DTS_VIEW, &Identity)) ||
        FAILED(Hr = IDirect3DDevice9_SetTransform(T->Device, D3DTS_PROJECTION, &Identity)) ||
        FAILED(Hr = IDirect3DDevice9_SetFVF(T->Device, FVF)) ||
        FAILED(Hr = IDirect3DDevice9_SetStreamSource(T->Device, 0, T->Buffer, 0, sizeof(VERTEX))) ||
        FAILED(Hr = IDirect3DDevice9_Clear(T->Device, 0, NULL, D3DCLEAR_TARGET, 0xff000000UL | CLEAR, 1.0f, 0)))
        return Hr;
    return IDirect3DDevice9_BeginScene(T->Device);
}

static BOOL Compare(TEST *T, const char *Name)
{
    D3DLOCKED_RECT Locked;
    UINT Bad = 0, FirstX = 0, FirstY = 0, x, y;
    DWORD First = 0;
    HRESULT Hr;

    Hr = IDirect3DDevice9_GetRenderTargetData(T->Device, T->Target, T->Readback);
    if (SUCCEEDED(Hr))
        Hr = IDirect3DSurface9_LockRect(T->Readback, &Locked, NULL, D3DLOCK_READONLY);
    if (FAILED(Hr))
    {
        Print("FAIL %s: readback returned 0x%08lx", Name, (ULONG)Hr);
        return FALSE;
    }
    for (y = 0; y < SIZE; ++y)
        for (x = 0; x < SIZE; ++x)
        {
            const DWORD Pixel = ((const DWORD *)((const BYTE *)Locked.pBits + y * Locked.Pitch))[x] & 0xffffffUL;
            if (Pixel != T->Expected[y][x] && Bad++ == 0)
            {
                First = Pixel;
                FirstX = x;
                FirstY = y;
            }
        }
    IDirect3DSurface9_UnlockRect(T->Readback);
    if (Bad == 0)
        Print("PASS %s", Name);
    else
        Print("FAIL %s: %u wrong pixels, first (%u, %u) is %06lx, expected %06lx", Name, Bad,
              FirstX, FirstY, First, T->Expected[FirstY][FirstX]);
    return Bad == 0;
}

int main(void)
{
    static const struct { const char *Name; HRESULT (*Run)(TEST *); } Cases[] =
    {
        {"two_viewports", TwoViewports},
        {"many_viewports", ManyViewports},
        {"two_transforms", TwoTransforms},
        {"lock_between_draws", LockBetweenDraws},
    };
    static TEST T;
    D3DPRESENT_PARAMETERS Parameters;
    IDirect3D9 *Direct3D = NULL;
    CREATE9 Create;
    HMODULE Module;
    HWND Window = NULL;
    UINT i, Failed = 0;
    int Result = 2;
    HRESULT Hr;

    CreateDirectoryA("C:\\PS4-Tests", NULL);
    Log = CreateFileA("C:\\PS4-Tests\\ps4d3d9test-" ARCH ".log", FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    Module = LoadLibraryA("d3d9.dll");
    Create = Module ? (CREATE9)(void *)GetProcAddress(Module, "Direct3DCreate9") : NULL;
    Direct3D = Create ? Create(D3D_SDK_VERSION) : NULL;
    if (Direct3D == NULL)
    {
        Print("FATAL: no Direct3D 9");
        goto Cleanup;
    }
    Window = CreateWindowA("static", "ps4d3d9test", WS_POPUP, 0, 0, SIZE, SIZE, NULL, NULL, NULL, NULL);
    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.BackBufferWidth = SIZE;
    Parameters.BackBufferHeight = SIZE;
    Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    Parameters.BackBufferCount = 1;
    Parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Parameters.hDeviceWindow = Window;
    Parameters.Windowed = TRUE;
    Parameters.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    Hr = IDirect3D9_CreateDevice(Direct3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Window,
                                 D3DCREATE_SOFTWARE_VERTEXPROCESSING, &Parameters, &T.Device);
    if (SUCCEEDED(Hr))
        Hr = IDirect3DDevice9_CreateRenderTarget(T.Device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0,
                                                 FALSE, &T.Target, NULL);
    if (SUCCEEDED(Hr))
        Hr = IDirect3DDevice9_CreateOffscreenPlainSurface(T.Device, SIZE, SIZE, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM,
                                                          &T.Readback, NULL);
    if (SUCCEEDED(Hr))
        Hr = IDirect3DDevice9_CreateVertexBuffer(T.Device, (SIZE / 4) * (SIZE / 4) * 6 * sizeof(VERTEX), 0, 0,
                                                 D3DPOOL_DEFAULT, &T.Buffer, NULL);
    if (FAILED(Hr))
    {
        Print("FATAL: device or resources returned 0x%08lx", (ULONG)Hr);
        goto Cleanup;
    }
    Print("ps4d3d9test " ARCH ", ps4d3d9.dll %s", GetModuleHandleA("ps4d3d9.dll") ? "loaded" :
          "NOT loaded: the results are not those of the PS4 driver");

    for (i = 0; i < ARRAYSIZE(Cases); ++i)
    {
        Print("RUN  %s", Cases[i].Name);
        Hr = Prepare(&T);
        if (SUCCEEDED(Hr))
        {
            Hr = Cases[i].Run(&T);
            IDirect3DDevice9_EndScene(T.Device);
        }
        if (FAILED(Hr))
        {
            Print("FAIL %s: a call returned 0x%08lx", Cases[i].Name, (ULONG)Hr);
            ++Failed;
        }
        else if (!Compare(&T, Cases[i].Name))
            ++Failed;
    }
    Print("%u of %u cases failed", Failed, (UINT)ARRAYSIZE(Cases));
    Result = Failed != 0;

Cleanup:
    if (T.Buffer != NULL)
        IDirect3DVertexBuffer9_Release(T.Buffer);
    if (T.Readback != NULL)
        IDirect3DSurface9_Release(T.Readback);
    if (T.Target != NULL)
        IDirect3DSurface9_Release(T.Target);
    if (T.Device != NULL)
        IDirect3DDevice9_Release(T.Device);
    if (Direct3D != NULL)
        IDirect3D9_Release(Direct3D);
    if (Window != NULL)
        DestroyWindow(Window);
    if (Log != INVALID_HANDLE_VALUE)
        CloseHandle(Log);
    return Result;
}
