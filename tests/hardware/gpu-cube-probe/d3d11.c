/* SPDX-License-Identifier: GPL-3.0-or-later */
#define COBJMACROS

#include "common.h"

#include <initguid.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <string.h>

static const char CubeD3D11Shader[] =
    "struct VertexIn { float4 Position : POSITION; float4 Color : COLOR; };\n"
    "struct VertexOut { float4 Position : SV_Position; float4 Color : COLOR; };\n"
    "VertexOut VSMain(VertexIn Input) { VertexOut Output; Output.Position = Input.Position; Output.Color = Input.Color; return Output; }\n"
    "float4 PSMain(VertexOut Input) : SV_Target { return Input.Color; }\n";

static HRESULT CubeD3D11ReadPixels(
    ID3D11Device *Device,
    ID3D11DeviceContext *Context,
    ID3D11Texture2D *BackBuffer,
    CUBE_RESULT *Result)
{
    D3D11_TEXTURE2D_DESC Description;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    ID3D11Texture2D *Readback = NULL;
    UINT X, Y;
    HRESULT Hr;

    ID3D11Texture2D_GetDesc(BackBuffer, &Description);
    Description.Usage = D3D11_USAGE_STAGING;
    Description.BindFlags = 0;
    Description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Description.MiscFlags = 0;
    Hr = ID3D11Device_CreateTexture2D(
        Device, &Description, NULL, &Readback);
    if (FAILED(Hr))
        return Hr;
    ID3D11DeviceContext_CopyResource(
        Context, (ID3D11Resource *)Readback, (ID3D11Resource *)BackBuffer);
    Hr = ID3D11DeviceContext_Map(
        Context, (ID3D11Resource *)Readback, 0, D3D11_MAP_READ, 0, &Mapped);
    if (SUCCEEDED(Hr))
    {
        Result->TotalSamples = 25;
        for (Y = 0; Y < 5; ++Y)
        {
            for (X = 0; X < 5; ++X)
            {
                const BYTE *Pixel = (const BYTE *)Mapped.pData +
                    (SIZE_T)((Description.Height - 1) * (Y + 1) / 6) * Mapped.RowPitch +
                    (SIZE_T)((Description.Width - 1) * (X + 1) / 6) * 4;
                DWORD Rgb = Pixel[0] | ((DWORD)Pixel[1] << 8) |
                            ((DWORD)Pixel[2] << 16);

                Result->NonBlackSamples += Rgb != 0;
            }
        }
        ID3D11DeviceContext_Unmap(
            Context, (ID3D11Resource *)Readback, 0);
    }
    ID3D11Texture2D_Release(Readback);
    return Hr;
}

BOOL CubeD3D11(HWND Window, CUBE_RESULT *Result)
{
    static const D3D_FEATURE_LEVEL FeatureLevels[] =
    {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,
         D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16,
         D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    DXGI_SWAP_CHAIN_DESC SwapDesc = {0};
    D3D11_BUFFER_DESC BufferDesc = {0};
    D3D11_RASTERIZER_DESC RasterizerDesc = {0};
    D3D11_VIEWPORT Viewport = {0};
    D3D11_MAPPED_SUBRESOURCE Mapped;
    CUBE_CLIP_VERTEX Vertices[CUBE_VERTEX_COUNT];
    IDXGISwapChain *SwapChain = NULL;
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    ID3D11Texture2D *BackBuffer = NULL;
    ID3D11RenderTargetView *Target = NULL;
    ID3D11VertexShader *VertexShader = NULL;
    ID3D11PixelShader *PixelShader = NULL;
    ID3D11InputLayout *Layout = NULL;
    ID3D11Buffer *Buffer = NULL;
    ID3D11RasterizerState *Rasterizer = NULL;
    ID3DBlob *VertexCode = NULL, *PixelCode = NULL, *Errors = NULL;
    D3D_FEATURE_LEVEL FeatureLevel = 0;
    DWORD Start, Elapsed;
    UINT Stride = sizeof(CUBE_CLIP_VERTEX), Offset = 0;
    BOOL Sampled = FALSE, ScreenSampled = FALSE, Passed = FALSE;
    HRESULT Hr;

    SwapDesc.BufferDesc.Width = CUBE_WIDTH;
    SwapDesc.BufferDesc.Height = CUBE_HEIGHT;
    SwapDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    SwapDesc.SampleDesc.Count = 1;
    SwapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    SwapDesc.BufferCount = 1;
    SwapDesc.OutputWindow = Window;
    SwapDesc.Windowed = TRUE;
    SwapDesc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    Hr = D3D11CreateDeviceAndSwapChain(
        NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0,
        FeatureLevels, ARRAYSIZE(FeatureLevels), D3D11_SDK_VERSION,
        &SwapDesc, &SwapChain, &Device, &FeatureLevel, &Context);
    Result->FeatureLevel = FeatureLevel;
    if (FAILED(Hr))
        return CubeFail(Result, "create-hardware-device", Hr);

    Hr = IDXGISwapChain_GetBuffer(
        SwapChain, 0, &IID_ID3D11Texture2D, (void **)&BackBuffer);
    if (FAILED(Hr))
    {
        CubeFail(Result, "get-back-buffer", Hr);
        goto cleanup;
    }
    Hr = ID3D11Device_CreateRenderTargetView(
        Device, (ID3D11Resource *)BackBuffer, NULL, &Target);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-render-target", Hr);
        goto cleanup;
    }

    Hr = D3DCompile(
        CubeD3D11Shader, sizeof(CubeD3D11Shader) - 1,
        NULL, NULL, NULL, "VSMain", "vs_4_0", 0, 0,
        &VertexCode, &Errors);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors), Errors = NULL;
    if (FAILED(Hr))
    {
        CubeFail(Result, "compile-vertex-shader", Hr);
        goto cleanup;
    }
    Hr = D3DCompile(
        CubeD3D11Shader, sizeof(CubeD3D11Shader) - 1,
        NULL, NULL, NULL, "PSMain", "ps_4_0", 0, 0,
        &PixelCode, &Errors);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors), Errors = NULL;
    if (FAILED(Hr))
    {
        CubeFail(Result, "compile-pixel-shader", Hr);
        goto cleanup;
    }
    Hr = ID3D11Device_CreateVertexShader(
        Device,
        ID3D10Blob_GetBufferPointer(VertexCode),
        ID3D10Blob_GetBufferSize(VertexCode),
        NULL,
        &VertexShader);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-vertex-shader", Hr);
        goto cleanup;
    }
    Hr = ID3D11Device_CreatePixelShader(
        Device,
        ID3D10Blob_GetBufferPointer(PixelCode),
        ID3D10Blob_GetBufferSize(PixelCode),
        NULL,
        &PixelShader);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-pixel-shader", Hr);
        goto cleanup;
    }
    Hr = ID3D11Device_CreateInputLayout(
        Device,
        Elements,
        ARRAYSIZE(Elements),
        ID3D10Blob_GetBufferPointer(VertexCode),
        ID3D10Blob_GetBufferSize(VertexCode),
        &Layout);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-input-layout", Hr);
        goto cleanup;
    }

    BufferDesc.ByteWidth = sizeof(Vertices);
    BufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    BufferDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    BufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    Hr = ID3D11Device_CreateBuffer(Device, &BufferDesc, NULL, &Buffer);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-vertex-buffer", Hr);
        goto cleanup;
    }
    RasterizerDesc.FillMode = D3D11_FILL_SOLID;
    RasterizerDesc.CullMode = D3D11_CULL_NONE;
    RasterizerDesc.DepthClipEnable = TRUE;
    Hr = ID3D11Device_CreateRasterizerState(
        Device, &RasterizerDesc, &Rasterizer);
    if (FAILED(Hr))
    {
        CubeFail(Result, "create-rasterizer-state", Hr);
        goto cleanup;
    }

    Viewport.Width = CUBE_WIDTH;
    Viewport.Height = CUBE_HEIGHT;
    Viewport.MaxDepth = 1.0f;
    ID3D11DeviceContext_RSSetState(Context, Rasterizer);
    ID3D11DeviceContext_RSSetViewports(Context, 1, &Viewport);
    ID3D11DeviceContext_OMSetRenderTargets(Context, 1, &Target, NULL);
    ID3D11DeviceContext_IASetInputLayout(Context, Layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(
        Context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(
        Context, 0, 1, &Buffer, &Stride, &Offset);
    ID3D11DeviceContext_VSSetShader(Context, VertexShader, NULL, 0);
    ID3D11DeviceContext_PSSetShader(Context, PixelShader, NULL, 0);

    Start = GetTickCount();
    while (CubeLoopShouldContinue(Result, Start, &Elapsed))
    {
        static const FLOAT Black[4] = {0.0f, 0.0f, 0.0f, 1.0f};

        CubeBuildClipVertices(Vertices, Elapsed);
        Hr = ID3D11DeviceContext_Map(
            Context,
            (ID3D11Resource *)Buffer,
            0,
            D3D11_MAP_WRITE_DISCARD,
            0,
            &Mapped);
        if (FAILED(Hr))
        {
            CubeFail(Result, "map-vertex-buffer", Hr);
            goto cleanup;
        }
        memcpy(Mapped.pData, Vertices, sizeof(Vertices));
        ID3D11DeviceContext_Unmap(
            Context, (ID3D11Resource *)Buffer, 0);
        ID3D11DeviceContext_ClearRenderTargetView(Context, Target, Black);
        ID3D11DeviceContext_Draw(Context, CUBE_VERTEX_COUNT, 0);
        if (!Sampled)
        {
            Hr = CubeD3D11ReadPixels(Device, Context, BackBuffer, Result);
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
        Hr = IDXGISwapChain_Present(SwapChain, 0, 0);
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
    if (Context != NULL)
        ID3D11DeviceContext_ClearState(Context);
    if (Errors != NULL)
        ID3D10Blob_Release(Errors);
    if (Rasterizer != NULL)
        ID3D11RasterizerState_Release(Rasterizer);
    if (Buffer != NULL)
        ID3D11Buffer_Release(Buffer);
    if (Layout != NULL)
        ID3D11InputLayout_Release(Layout);
    if (PixelShader != NULL)
        ID3D11PixelShader_Release(PixelShader);
    if (VertexShader != NULL)
        ID3D11VertexShader_Release(VertexShader);
    if (PixelCode != NULL)
        ID3D10Blob_Release(PixelCode);
    if (VertexCode != NULL)
        ID3D10Blob_Release(VertexCode);
    if (Target != NULL)
        ID3D11RenderTargetView_Release(Target);
    if (BackBuffer != NULL)
        ID3D11Texture2D_Release(BackBuffer);
    if (SwapChain != NULL)
        IDXGISwapChain_Release(SwapChain);
    if (Context != NULL)
        ID3D11DeviceContext_Release(Context);
    if (Device != NULL)
        ID3D11Device_Release(Device);
    return Passed;
}
