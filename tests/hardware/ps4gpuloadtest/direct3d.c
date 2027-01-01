/*
 * PROJECT:     PS4OpenNT desktop load test
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Direct3D 9 and 11 windows that present with the display
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#define COBJMACROS
#include "load.h"

#include <initguid.h>
#include <d3d9.h>
#include <d3d11.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 640, HEIGHT = 480, SHAPES = 65 };

typedef struct { int x, y, Width, Height; DWORD Color; } SHAPE;
typedef struct { float x, y, z, w; DWORD Color; } VERTEX;

/* The background and 64 squares that move. Later ones cover earlier ones. */
static void MakeShapes(UINT Frame, SHAPE *Shapes, VERTEX *Vertices)
{
    static const BYTE Corner[6] = {0, 1, 2, 2, 1, 3};
    UINT i, j;

    for (i = 0; i < SHAPES; ++i)
    {
        SHAPE *Shape = &Shapes[i];

        Shape->Width = Shape->Height = 24 + i % 5 * 8;
        Shape->x = (i * 97 + Frame * (1 + i % 4)) % (WIDTH - Shape->Width);
        Shape->y = (i * 61 + Frame * (1 + i % 3)) % (HEIGHT - Shape->Height);
        Shape->Color = 0xff000000UL | ((i * 0x10000 + Frame + 1) * 0x9e3779b1U) >> 8;
        if (i == 0)
        {
            Shape->x = Shape->y = 0;
            Shape->Width = WIDTH;
            Shape->Height = HEIGHT;
        }
        for (j = 0; j < 6; ++j, ++Vertices)
        {
            /* A quarter of a pixel keeps the edges off the centers of Direct3D 9 and 11. */
            Vertices->x = (float)(Shape->x + (Corner[j] & 1) * Shape->Width) - 0.25f;
            Vertices->y = (float)(Shape->y + (Corner[j] >> 1) * Shape->Height) - 0.25f;
            Vertices->z = 0.5f;
            Vertices->w = 1.0f;
            Vertices->Color = Shape->Color;
        }
    }
}

static void DrawExpected(PICTURE *Expected, const SHAPE *Shapes)
{
    int i, x, y;

    for (i = 0; i < SHAPES; ++i)
        for (y = Shapes[i].y; y < Shapes[i].y + Shapes[i].Height; ++y)
            for (x = Shapes[i].x; x < Shapes[i].x + Shapes[i].Width; ++x)
                Expected->Bits[y * WIDTH + x] = Shapes[i].Color & 0xffffffUL;
}

static void CheckImage(SCENE *Scene, const PICTURE *Expected, const void *Bits, UINT Pitch)
{
    char Text[160] = "";
    const UINT Bad = Compare(Expected, Bits, Pitch, 0, Text, sizeof(Text) - 1);

    if (Bad == 0)
        ++Scene->Images;
    else
        SceneError(Scene, "%u wrong pixels in the back buffer of frame %u, %s", Bad, Scene->Frames, Text);
}

/* Describes a failed call. TRUE if the call worked. */
static BOOL Worked(SCENE *Scene, HRESULT Result, const char *Call)
{
    if (SUCCEEDED(Result))
        return TRUE;
    Scene->Lost = Result == DXGI_ERROR_DEVICE_REMOVED || Result == DXGI_ERROR_DEVICE_HUNG ||
                  Result == DXGI_ERROR_DEVICE_RESET || Result == D3DERR_DEVICELOST ||
                  Result == (HRESULT)0x88760870 /* D3DERR_DEVICEREMOVED */ ||
                  Result == (HRESULT)0x88760874 /* D3DERR_DEVICEHUNG */;
    SceneError(Scene, "%s%s returned 0x%08lx", Scene->Lost ? "GPU timeout or lost device, " : "", Call,
               (ULONG)Result);
    return FALSE;
}

static void PrintModule(const char *Name)
{
    char Path[MAX_PATH];
    HMODULE Module = GetModuleHandleA(Name);

    if (Module != NULL && GetModuleFileNameA(Module, Path, sizeof(Path)))
        Print("  %s: %s", Name, Path);
    else
        Print("  %s: not loaded, so the results are not those of the PS4 driver", Name);
}

void Present9(SCENE *Scene)
{
    HMODULE Module = LoadLibraryA("d3d9.dll");
    IDirect3D9 *(WINAPI *Create)(UINT) =
        Module ? (IDirect3D9 *(WINAPI *)(UINT))(void *)GetProcAddress(Module, "Direct3DCreate9") : NULL;
    IDirect3D9 *Direct3D = Create ? Create(D3D_SDK_VERSION) : NULL;
    IDirect3DDevice9 *Device = NULL;
    IDirect3DSurface9 *BackBuffer, *Readback = NULL;
    HWND Window = OpenWindow("ps4gpuloadtest Direct3D 9", WIDTH, HEIGHT);
    D3DPRESENT_PARAMETERS Parameters;
    PICTURE Expected = {0};
    HRESULT Hr;

    if (Direct3D == NULL || Window == NULL || !CreatePicture(&Expected, WIDTH, HEIGHT))
    {
        SceneError(Scene, "%s", Direct3D ? "no window" : "no Direct3D 9");
        goto Done;
    }
    ShowWindow(Window, SW_SHOWNOACTIVATE);
    ZeroMemory(&Parameters, sizeof(Parameters));
    Parameters.BackBufferWidth = WIDTH;
    Parameters.BackBufferHeight = HEIGHT;
    Parameters.BackBufferFormat = D3DFMT_X8R8G8B8;
    Parameters.BackBufferCount = 1;
    Parameters.SwapEffect = D3DSWAPEFFECT_DISCARD;
    Parameters.hDeviceWindow = Window;
    Parameters.Windowed = TRUE;
    Parameters.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    Hr = IDirect3D9_CreateDevice(Direct3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Window,
                                 D3DCREATE_HARDWARE_VERTEXPROCESSING, &Parameters, &Device);
    if (FAILED(Hr))
        Hr = IDirect3D9_CreateDevice(Direct3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, Window,
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING, &Parameters, &Device);
    if (!Worked(Scene, Hr, "CreateDevice") ||
        !Worked(Scene, IDirect3DDevice9_CreateOffscreenPlainSurface(Device, WIDTH, HEIGHT, D3DFMT_X8R8G8B8,
                                                                     D3DPOOL_SYSTEMMEM, &Readback, NULL),
                "CreateOffscreenPlainSurface"))
        goto Done;
    PrintModule("ps4d3d9.dll");
    /* gpu-session.py looks for this text, as ps4d3d9test prints it. */
    if (GetModuleHandleA("ps4d3d9.dll"))
        Print("  ps4d3d9.dll loaded");
    IDirect3DDevice9_SetRenderState(Device, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_ZENABLE, D3DZB_FALSE);
    IDirect3DDevice9_SetRenderState(Device, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetTextureStageState(Device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(Device, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice9_SetFVF(Device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);

    while (NextFrame(Scene))
    {
        const BOOL Check = CheckDue(Scene, 1000);
        SHAPE Shapes[SHAPES];
        VERTEX Vertices[SHAPES * 6];
        int i;

        MakeShapes(Scene->Frames, Shapes, Vertices);
        Hr = IDirect3DDevice9_BeginScene(Device);
        for (i = 0; i < SHAPES && SUCCEEDED(Hr); ++i)
            Hr = IDirect3DDevice9_DrawPrimitiveUP(Device, D3DPT_TRIANGLELIST, 2, &Vertices[i * 6], sizeof(VERTEX));
        if (SUCCEEDED(Hr))
            Hr = IDirect3DDevice9_EndScene(Device);
        if (!Worked(Scene, Hr, "drawing"))
            break;
        if (Check)
        {
            const double Begun = Now();
            D3DLOCKED_RECT Locked;

            DrawExpected(&Expected, Shapes);
            Hr = IDirect3DDevice9_GetBackBuffer(Device, 0, 0, D3DBACKBUFFER_TYPE_MONO, &BackBuffer);
            if (SUCCEEDED(Hr))
            {
                Hr = IDirect3DDevice9_GetRenderTargetData(Device, BackBuffer, Readback);
                IDirect3DSurface9_Release(BackBuffer);
            }
            if (SUCCEEDED(Hr))
                Hr = IDirect3DSurface9_LockRect(Readback, &Locked, NULL, D3DLOCK_READONLY);
            if (!Worked(Scene, Hr, "reading the back buffer"))
                break;
            CheckImage(Scene, &Expected, Locked.pBits, Locked.Pitch);
            IDirect3DSurface9_UnlockRect(Readback);
            CheckDone(Scene, Begun);
        }
        if (!Worked(Scene, IDirect3DDevice9_Present(Device, NULL, NULL, NULL, NULL), "Present"))
            break;
        if (Check)
        {
            const double Begun = Now();

            CheckScreen(Scene, Window, &Expected);
            CheckDone(Scene, Begun);
        }
    }
Done:
    if (Readback != NULL)
        IDirect3DSurface9_Release(Readback);
    if (Device != NULL)
        IDirect3DDevice9_Release(Device);
    if (Direct3D != NULL)
        IDirect3D9_Release(Direct3D);
    if (Window != NULL)
        DestroyWindow(Window);
    DeletePicture(&Expected);
}

typedef HRESULT (WINAPI *COMPILE)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *,
                                  UINT, UINT, ID3DBlob **, ID3DBlob **);

static const char Shader[] =
    "struct VO { nointerpolation float4 c : COLOR; float4 p : SV_Position; };\n"
    "VO vs(float2 p : POSITION, float4 c : COLOR) {\n"
    "  VO o; o.c = c; o.p = float4(p.x / 320 - 1, 1 - p.y / 240, 0.5, 1); return o; }\n"
    "float4 ps(VO i) : SV_Target { return i.c; }\n";

typedef struct
{
    ID3D11Device *Device;
    ID3D11DeviceContext *Context;
    IDXGISwapChain *Chain;
    ID3D11Texture2D *BackBuffer, *Readback;
    ID3D11RenderTargetView *View;
    ID3D11Buffer *Vertices;
    ID3D11InputLayout *Layout;
    ID3D11VertexShader *VertexShader;
    ID3D11PixelShader *PixelShader;
    ID3D11RasterizerState *Rasterizer;
} OBJECTS11;

static BOOL CreateDevice11(SCENE *Scene, HWND Window, OBJECTS11 *O)
{
    HMODULE Module = LoadLibraryA("d3d11.dll");
    PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN Create =
        Module ? (PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN)(void *)GetProcAddress(Module, "D3D11CreateDeviceAndSwapChain")
               : NULL;
    static const DXGI_SWAP_EFFECT Effects[2] = {DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD};
    DXGI_SWAP_CHAIN_DESC Desc;
    HRESULT Hr = E_FAIL;
    int i;

    if (Create == NULL)
    {
        SceneError(Scene, "no Direct3D 11");
        return FALSE;
    }
    for (i = 0; i < 2 && FAILED(Hr); ++i)
    {
        ZeroMemory(&Desc, sizeof(Desc));
        Desc.BufferDesc.Width = WIDTH;
        Desc.BufferDesc.Height = HEIGHT;
        Desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        Desc.SampleDesc.Count = 1;
        Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        Desc.BufferCount = 2;
        Desc.OutputWindow = Window;
        Desc.Windowed = TRUE;
        Desc.SwapEffect = Effects[i];
        Hr = Create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Desc, &O->Chain, &O->Device,
                    NULL, &O->Context);
        if (SUCCEEDED(Hr))
            Print("  Swap chain: %s", i == 0 ? "flip model" : "bit-block transfer, the flip model failed");
    }
    return Worked(Scene, Hr, "D3D11CreateDeviceAndSwapChain");
}

static BOOL CreateObjects11(SCENE *Scene, OBJECTS11 *O)
{
    static const D3D11_INPUT_ELEMENT_DESC Elements[2] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, FIELD_OFFSET(VERTEX, Color), D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    HMODULE Module = LoadLibraryA("d3dcompiler_47.dll");
    COMPILE Compile = Module ? (COMPILE)(void *)GetProcAddress(Module, "D3DCompile") : NULL;
    ID3DBlob *Vs = NULL, *Ps = NULL;
    D3D11_TEXTURE2D_DESC Texture;
    D3D11_BUFFER_DESC Buffer;
    D3D11_RASTERIZER_DESC Rasterizer;
    BOOL Result = FALSE;

    if (Compile == NULL)
    {
        SceneError(Scene, "no d3dcompiler_47.dll");
        return FALSE;
    }
    if (!Worked(Scene, Compile(Shader, sizeof(Shader) - 1, NULL, NULL, NULL, "vs", "vs_4_0", 0, 0, &Vs, NULL),
                "D3DCompile") ||
        !Worked(Scene, Compile(Shader, sizeof(Shader) - 1, NULL, NULL, NULL, "ps", "ps_4_0", 0, 0, &Ps, NULL),
                "D3DCompile"))
        goto Done;
    ZeroMemory(&Buffer, sizeof(Buffer));
    Buffer.ByteWidth = SHAPES * 6 * sizeof(VERTEX);
    Buffer.Usage = D3D11_USAGE_DYNAMIC;
    Buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    Buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ZeroMemory(&Rasterizer, sizeof(Rasterizer));
    Rasterizer.FillMode = D3D11_FILL_SOLID;
    Rasterizer.CullMode = D3D11_CULL_NONE;
    Rasterizer.DepthClipEnable = TRUE;
    if (!Worked(Scene, IDXGISwapChain_GetBuffer(O->Chain, 0, &IID_ID3D11Texture2D, (void **)&O->BackBuffer),
                "GetBuffer"))
        goto Done;
    ID3D11Texture2D_GetDesc(O->BackBuffer, &Texture);
    Texture.Usage = D3D11_USAGE_STAGING;
    Texture.BindFlags = 0;
    Texture.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Texture.MiscFlags = 0;
    Result = Worked(Scene, ID3D11Device_CreateTexture2D(O->Device, &Texture, NULL, &O->Readback),
                    "CreateTexture2D") &&
             Worked(Scene, ID3D11Device_CreateRenderTargetView(O->Device, (ID3D11Resource *)O->BackBuffer, NULL,
                                                               &O->View), "CreateRenderTargetView") &&
             Worked(Scene, ID3D11Device_CreateBuffer(O->Device, &Buffer, NULL, &O->Vertices), "CreateBuffer") &&
             Worked(Scene, ID3D11Device_CreateRasterizerState(O->Device, &Rasterizer, &O->Rasterizer),
                    "CreateRasterizerState") &&
             Worked(Scene, ID3D11Device_CreateInputLayout(O->Device, Elements, 2, ID3D10Blob_GetBufferPointer(Vs),
                                                          ID3D10Blob_GetBufferSize(Vs), &O->Layout),
                    "CreateInputLayout") &&
             Worked(Scene, ID3D11Device_CreateVertexShader(O->Device, ID3D10Blob_GetBufferPointer(Vs),
                                                           ID3D10Blob_GetBufferSize(Vs), NULL, &O->VertexShader),
                    "CreateVertexShader") &&
             Worked(Scene, ID3D11Device_CreatePixelShader(O->Device, ID3D10Blob_GetBufferPointer(Ps),
                                                          ID3D10Blob_GetBufferSize(Ps), NULL, &O->PixelShader),
                    "CreatePixelShader");
Done:
    if (Vs != NULL)
        ID3D10Blob_Release(Vs);
    if (Ps != NULL)
        ID3D10Blob_Release(Ps);
    return Result;
}

/* One frame up to Present. With Check it is also read back. */
static BOOL Draw11(SCENE *Scene, OBJECTS11 *O, PICTURE *Expected, BOOL Check)
{
    static const D3D11_VIEWPORT Viewport = {0, 0, WIDTH, HEIGHT, 0, 1};
    const UINT Stride = sizeof(VERTEX), Offset = 0;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    SHAPE Shapes[SHAPES];
    VERTEX Vertices[SHAPES * 6];
    double Begun;
    UINT i;

    MakeShapes(Scene->Frames, Shapes, Vertices);
    if (!Worked(Scene, ID3D11DeviceContext_Map(O->Context, (ID3D11Resource *)O->Vertices, 0, D3D11_MAP_WRITE_DISCARD,
                                               0, &Mapped), "Map"))
        return FALSE;
    memcpy(Mapped.pData, Vertices, sizeof(Vertices));
    ID3D11DeviceContext_Unmap(O->Context, (ID3D11Resource *)O->Vertices, 0);

    /* Present with the flip model takes the target away. */
    ID3D11DeviceContext_OMSetRenderTargets(O->Context, 1, &O->View, NULL);
    ID3D11DeviceContext_RSSetViewports(O->Context, 1, &Viewport);
    ID3D11DeviceContext_RSSetState(O->Context, O->Rasterizer);
    ID3D11DeviceContext_IASetInputLayout(O->Context, O->Layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(O->Context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(O->Context, 0, 1, &O->Vertices, &Stride, &Offset);
    ID3D11DeviceContext_VSSetShader(O->Context, O->VertexShader, NULL, 0);
    ID3D11DeviceContext_PSSetShader(O->Context, O->PixelShader, NULL, 0);
    for (i = 0; i < SHAPES; ++i)
        ID3D11DeviceContext_Draw(O->Context, 6, i * 6);
    if (!Check)
        return TRUE;

    Begun = Now();
    DrawExpected(Expected, Shapes);
    ID3D11DeviceContext_CopyResource(O->Context, (ID3D11Resource *)O->Readback, (ID3D11Resource *)O->BackBuffer);
    if (!Worked(Scene, ID3D11DeviceContext_Map(O->Context, (ID3D11Resource *)O->Readback, 0, D3D11_MAP_READ, 0,
                                               &Mapped), "reading the back buffer"))
        return FALSE;
    CheckImage(Scene, Expected, Mapped.pData, Mapped.RowPitch);
    ID3D11DeviceContext_Unmap(O->Context, (ID3D11Resource *)O->Readback, 0);
    CheckDone(Scene, Begun);
    return TRUE;
}

#define RELEASE(Object) do { if (Object) IUnknown_Release((IUnknown *)(Object)); } while (0)

void Present11(SCENE *Scene)
{
    HWND Window = OpenWindow("ps4gpuloadtest Direct3D 11", WIDTH, HEIGHT);
    PICTURE Expected = {0};
    OBJECTS11 O;

    ZeroMemory(&O, sizeof(O));
    if (Window == NULL || !CreatePicture(&Expected, WIDTH, HEIGHT))
    {
        SceneError(Scene, "no window, error %lu", GetLastError());
        goto Done;
    }
    ShowWindow(Window, SW_SHOWNOACTIVATE);
    if (!CreateDevice11(Scene, Window, &O) || !CreateObjects11(Scene, &O))
        goto Done;
    PrintModule("ps4d3d11.dll");
    while (NextFrame(Scene))
    {
        const BOOL Check = CheckDue(Scene, 1000);
        HRESULT Hr;

        if (!Draw11(Scene, &O, &Expected, Check))
            break;
        Hr = IDXGISwapChain_Present(O.Chain, 1, 0);
        if (!Worked(Scene, Hr, "Present"))
            break;
        if (Hr == DXGI_STATUS_OCCLUDED) /* A success code, but the frame was not presented. */
        {
            SceneError(Scene, "Present reports that the window is not visible");
            break;
        }
        if (Check)
        {
            const double Begun = Now();

            CheckScreen(Scene, Window, &Expected);
            CheckDone(Scene, Begun);
        }
    }
Done:
    if (O.Context != NULL)
        ID3D11DeviceContext_ClearState(O.Context);
    RELEASE(O.Rasterizer);
    RELEASE(O.PixelShader);
    RELEASE(O.VertexShader);
    RELEASE(O.Layout);
    RELEASE(O.Vertices);
    RELEASE(O.View);
    RELEASE(O.Readback);
    RELEASE(O.BackBuffer);
    RELEASE(O.Chain);
    RELEASE(O.Context);
    RELEASE(O.Device);
    if (Window != NULL)
        DestroyWindow(Window);
    DeletePicture(&Expected);
}
