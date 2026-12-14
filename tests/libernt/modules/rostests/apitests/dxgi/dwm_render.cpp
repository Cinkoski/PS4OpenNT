/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Pixel verification of the native DWM draw and copy path.
 */

#include <apitest.h>
#include <initguid.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdarg.h>
#include <libernt/dwmprof.h>
#include <libernt/dwmpresenttracenames.h>
#include "gpud3dshader.h"
#include "gpuquery.h"

namespace
{
const UINT Width = 800, Height = 600;
const WCHAR WindowClassName[] = L"DwmPixelRegression";
const DWORD Background = 0xff204060, Foreground = 0xff40c080;
const DWORD Colors[] = {0xffe02040, 0xff20c060, 0xff4060e0, 0xffe0c020};
const UINT ShadowX = Width / 2, ShadowY = Height / 2;
const char DualSourceShader[] =
    "void DualSourcePS(out float4 color : SV_Target0, out float4 coverage : SV_Target1)\n"
    "{ color = float4(0, 0, 0, 0.5); coverage = float4(0.75, 0.5, 0.25, 0.5); }\n";

enum DrawMode
{
    DrawClear, DrawSolid, DrawScissor, DrawCopy, DrawAlphaBlend, DrawShadow, DrawEmptyScissor,
    DrawWhiteClear, DrawAlphaUnblended, DrawAlphaReplace, DrawBlendSource, DrawBlendDestination
};

const struct
{
    UINT X;
    DWORD Expected;
} ShadowProbes[] = {
    {ShadowX - 40, 0xffffffff}, {ShadowX - 8, 0xffe8e8e8},
    {ShadowX - 1, 0xffc6c6c6}, {ShadowX, 0xffffffff},
};

struct TestState
{
    HMODULE Runtime, Compiler, Profiler;
    HWND Window;
    ATOM WindowClass;
    ID3D11Device *Device;
    ID3D11DeviceContext *Context;
    IDXGISwapChain *SwapChain;
    ID3D11Texture2D *Canvas, *Staging, *Source;
    ID3D11Texture2D *Depth;
    ID3D11DepthStencilView *DepthView;
    ID3D11RenderTargetView *Target;
    ID3D11ShaderResourceView *SourceView;
    ID3D11VertexShader *Vertex;
    ID3D11PixelShader *Solid, *Copy, *Shadow, *DualSource;
    ID3D11Buffer *Buffer;
    ID3D11RasterizerState *Rasterizer;
    ID3D11BlendState *Blend, *ReplaceBlend;
    ID3D11SamplerState *Sampler;
    ID3D11Query *Completion;
    HRESULT (WINAPI *StopProfile)(ULONG, DPT_SNAPSHOT *, ULONG);
    ULONG Session;
    UINT Failures, Checks, Presents;
};

template<class T> void Release(T *&Object)
{
    if (Object) Object->Release();
    Object = NULL;
}

void LogAt(const char *File, int Line, const char *Format, ...)
{
    char Buffer[768];
    va_list Args;
    va_start(Args, Format);
    _vsnprintf(Buffer, sizeof(Buffer) - 1, Format, Args);
    va_end(Args);
    Buffer[sizeof(Buffer) - 1] = 0;
    trace_(File, Line)("%s", Buffer);
    OutputDebugStringA(Buffer);
}

#define Log(...) LogAt(__FILE__, __LINE__, __VA_ARGS__)

bool Check(TestState &State, HRESULT Status, const char *Stage)
{
    ok(SUCCEEDED(Status), "%s failed: %#lx\n", Stage, Status);
    if (SUCCEEDED(Status)) return true;
    ++State.Failures;
    Log("DWM_RENDER_ERROR stage=%s status=%08lx\n", Stage, Status);
    return false;
}

bool WaitForGpu(TestState &State)
{
    State.Context->End(State.Completion);
    State.Context->Flush();
    DWORD Start = GetTickCount();
    do
    {
        BOOL Complete = FALSE;
        HRESULT Status = State.Context->GetData(State.Completion, &Complete, sizeof(Complete),
                                                D3D11_ASYNC_GETDATA_DONOTFLUSH);
        HRESULT DeviceStatus = State.Device->GetDeviceRemovedReason();
        if (FAILED(DeviceStatus)) return Check(State, DeviceStatus, "device_state");
        if (FAILED(Status)) return Check(State, Status, "gpu_completion");
        DWM_GPU_EVENT_POLL Poll = DwmGpuEventPoll(Status, Complete);
        if (Poll == DWM_GPU_EVENT_COMPLETE) return true;
        if (Poll == DWM_GPU_EVENT_REISSUE)
        {
            State.Context->End(State.Completion);
            State.Context->Flush();
        }
        Sleep(1);
    } while (GetTickCount() - Start < 5000);
    return Check(State, HRESULT_FROM_WIN32(ERROR_TIMEOUT), "gpu_completion_timeout");
}

void Color(FLOAT *Output, DWORD Pixel)
{
    Output[0] = ((Pixel >> 16) & 255) / 255.0f;
    Output[1] = ((Pixel >> 8) & 255) / 255.0f;
    Output[2] = (Pixel & 255) / 255.0f;
    Output[3] = 1.0f;
}

DWORD Expected(UINT Mode, UINT X, UINT Y)
{
    if (Mode == DrawClear) return Background;
    if (Mode == DrawSolid) return Foreground;
    if (Mode == DrawWhiteClear) return 0xffffffff;
    if (Mode == DrawAlphaUnblended || Mode == DrawAlphaReplace) return 0x80000000;
    if (Mode == DrawAlphaBlend) return 0xff808080;
    if (Mode == DrawBlendSource || Mode == DrawBlendDestination) return 0x80808080;
    if (Mode == DrawScissor)
        return X >= 37 && X < Width - 53 && Y >= 29 && Y < Height - 41 ? Foreground : Background;
    return Colors[(X >= Width / 2 ? 1 : 0) + (Y >= Height / 2 ? 2 : 0)];
}

bool Verify(TestState &State, ID3D11Texture2D *Texture, UINT Mode, const char *Stage,
            ID3D11Texture2D *Staging = NULL, const DWORD *ExpectedPixel = NULL,
            DWORD CompareMask = 0xffffffff)
{
    if (!Staging) Staging = State.Staging;
    State.Context->OMSetRenderTargets(0, NULL, NULL);
    State.Context->CopyResource(Staging, Texture);
    if (!WaitForGpu(State)) return false;
    D3D11_MAPPED_SUBRESOURCE Map = {};
    if (!Check(State, State.Context->Map(Staging, 0, D3D11_MAP_READ,
                                        D3D11_MAP_FLAG_DO_NOT_WAIT, &Map), "readback_map")) return false;
    UINT Mismatches = 0, FirstX = 0, FirstY = 0;
    UINT QuadMismatches[4] = {};
    DWORD QuadPixels[4] = {};
    UINT ColumnMismatches[4] = {};
    DWORD FirstActual = 0, FirstExpected = 0, Hash = 2166136261u;
    bool Valid = Map.pData && Map.RowPitch >= Width * sizeof(DWORD);
    if (Valid)
    {
        const bool ProbeShadow = Mode == DrawShadow;
        const UINT Top = ProbeShadow ? ShadowY + 60 : 0;
        const UINT Bottom = ProbeShadow ? Top + 1 : Height;
        const UINT Count = ProbeShadow ? ARRAYSIZE(ShadowProbes) : Width;
        for (UINT Y = Top; Y < Bottom; ++Y)
        {
            const DWORD *Row = reinterpret_cast<const DWORD *>(
                static_cast<const BYTE *>(Map.pData) + Y * Map.RowPitch);
            for (UINT I = 0; I < Count; ++I)
            {
                UINT X = ProbeShadow ? ShadowProbes[I].X : I;
                DWORD Actual = Row[X] & CompareMask;
                DWORD Wanted = (ExpectedPixel ? *ExpectedPixel :
                    ProbeShadow ? ShadowProbes[I].Expected : Expected(Mode, X, Y)) & CompareMask;
                UINT QuadLane = (Y & 1u) * 2u + (X & 1u);
                if (Mode == DrawAlphaBlend && X < 2 && Y < 2)
                    QuadPixels[QuadLane] = Actual;
                Hash = (Hash ^ Actual) * 16777619u;
                bool Match = true;
                for (UINT Shift = 0; Shift < 32; Shift += 8)
                {
                    int Difference = int((Actual >> Shift) & 255) - int((Wanted >> Shift) & 255);
                    if (Difference < -1 || Difference > 1) Match = false;
                }
                if (!Match)
                {
                    ++ColumnMismatches[X & 3u];
                    if (Mode == DrawAlphaBlend) ++QuadMismatches[QuadLane];
                    if (++Mismatches == 1)
                    {
                        FirstX = X; FirstY = Y; FirstActual = Actual; FirstExpected = Wanted;
                    }
                }
            }
        }
    }
    State.Context->Unmap(Staging, 0);
    ++State.Checks;
    bool Passed = Valid && !Mismatches;
    ok(Passed, "%s: %u wrong pixels; first %u,%u actual=%08lx expected=%08lx, pitch=%u\n",
       Stage, Mismatches, FirstX, FirstY, FirstActual, FirstExpected, Map.RowPitch);
    if (!Passed) ++State.Failures;
    Log("DWM_RENDER_PIXELS stage=%s pass=%u mismatch=%u first=%u,%u actual=%08lx expected=%08lx hash=%08lx pitch=%u bad_xmod4=%u,%u,%u,%u\n",
        Stage, Passed, Mismatches, FirstX, FirstY, FirstActual, FirstExpected, Hash, Map.RowPitch,
        ColumnMismatches[0], ColumnMismatches[1], ColumnMismatches[2], ColumnMismatches[3]);
    if (Mode == DrawAlphaBlend && Mismatches)
        Log("DWM_RENDER_BLEND_QUAD xy=00,10,01,11 mismatch=%u,%u,%u,%u samples=%08lx,%08lx,%08lx,%08lx\n",
            QuadMismatches[0], QuadMismatches[1], QuadMismatches[2], QuadMismatches[3],
            QuadPixels[0], QuadPixels[1], QuadPixels[2], QuadPixels[3]);
    return Passed;
}

void Draw(TestState &State, UINT Mode, ID3D11DepthStencilView *Depth = NULL,
          ID3D11BlendState *BlendOverride = NULL, const FLOAT *BlendFactor = NULL,
          ID3D11RenderTargetView *Target = NULL, ID3D11PixelShader *Shader = NULL)
{
    DwmD3dConstants Data = {};
    RECT Clip = {0, 0, Width, Height};
    Data.Rectangle[2] = Data.TargetSize[0] = Width;
    Data.Rectangle[3] = Data.TargetSize[1] = Height;
    Data.SourceSize[2] = 1;
    Color(Data.Brush, Foreground);
    if (Mode == DrawAlphaBlend || Mode == DrawAlphaUnblended || Mode == DrawAlphaReplace ||
        Mode == DrawBlendSource || Mode == DrawBlendDestination)
    {
        Color(Data.Brush, Mode == DrawBlendSource ? 0xffffffff : 0xff000000);
        Data.Brush[3] = 0.5f;
    }
    if (Mode == DrawShadow)
    {
        Clip.right = ShadowX;
        Data.CaptureRect[0] = ShadowX;
        Data.CaptureRect[1] = ShadowY;
        Data.SourceSize[0] = 200;
        Data.SourceSize[1] = 160;
        Data.Shadow[0] = 10.0f;
        Data.Shadow[1] = 20.0f / 3.0f;
        Data.Shadow[2] = 280;
        Data.Shadow[3] = 220;
        Data.Extra[2] = 255;
    }
    State.Context->UpdateSubresource(State.Buffer, 0, NULL, &Data, 0, 0);
    D3D11_VIEWPORT Viewport = {0, 0, FLOAT(Width), FLOAT(Height), 0, 1};
    if (Mode == DrawScissor) SetRect(&Clip, 37, 29, Width - 53, Height - 41);
    if (Mode == DrawEmptyScissor) SetRect(&Clip, 37, 29, 37, 29);
    State.Context->RSSetViewports(1, &Viewport);
    State.Context->RSSetScissorRects(1, &Clip);
    State.Context->RSSetState(State.Rasterizer);
    if (!Target) Target = State.Target;
    State.Context->OMSetRenderTargets(1, &Target, Depth);
    ID3D11BlendState *Blend = Mode == DrawAlphaBlend || Mode == DrawShadow ? State.Blend :
        Mode == DrawAlphaReplace ? State.ReplaceBlend : NULL;
    State.Context->OMSetBlendState(BlendOverride ? BlendOverride : Blend, BlendFactor, ~0u);
    State.Context->IASetInputLayout(NULL);
    State.Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    State.Context->VSSetShader(State.Vertex, NULL, 0);
    if (!Shader) Shader = Mode == DrawShadow ? State.Shadow : Mode == DrawCopy ? State.Copy : State.Solid;
    State.Context->PSSetShader(Shader, NULL, 0);
    State.Context->VSSetConstantBuffers(0, 1, &State.Buffer);
    State.Context->PSSetConstantBuffers(0, 1, &State.Buffer);
    State.Context->PSSetSamplers(0, 1, &State.Sampler);
    ID3D11ShaderResourceView *Views[2] = {Mode == DrawCopy ? State.SourceView : NULL, NULL};
    State.Context->PSSetShaderResources(0, 2, Views);
    State.Context->Draw(4, 0);
    Views[0] = NULL;
    State.Context->PSSetShaderResources(0, 2, Views);
}

bool VerifyShadow(TestState &State)
{
    const FLOAT White[4] = {1, 1, 1, 1};
    State.Context->ClearRenderTargetView(State.Target, White);
    Draw(State, DrawAlphaBlend);
    const bool BlendOk = Verify(State, State.Canvas, DrawAlphaBlend, "alpha_blend");
    State.Context->ClearRenderTargetView(State.Target, White);
    Draw(State, DrawShadow);
    const bool ShadowOk = Verify(State, State.Canvas, DrawShadow, "shadow_shader");

    State.Context->ClearRenderTargetView(State.Target, White);
    const bool ClearOk = Verify(State, State.Canvas, DrawWhiteClear, "alpha_white_clear");
    Draw(State, DrawAlphaUnblended);
    const bool UnblendedOk = Verify(State, State.Canvas, DrawAlphaUnblended, "alpha_unblended");
    State.Context->ClearRenderTargetView(State.Target, White);
    Draw(State, DrawAlphaReplace);
    const bool ReplaceOk = Verify(State, State.Canvas, DrawAlphaReplace, "alpha_replace");
    return BlendOk && ShadowOk && ClearOk && UnblendedOk && ReplaceOk;
}

bool VerifyBlendFactors(TestState &State)
{
    const FLOAT Black[4] = {0, 0, 0, 1};
    const FLOAT White[4] = {1, 1, 1, 1};
    const FLOAT Half[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    const struct
    {
        DrawMode Mode;
        D3D11_BLEND Source, Destination;
        const char *Stage;
    } Cases[] = {
        {DrawBlendSource, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ZERO, "blend_src_factor"},
        {DrawBlendDestination, D3D11_BLEND_ZERO, D3D11_BLEND_BLEND_FACTOR, "blend_dst_factor"},
        {DrawBlendDestination, D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_ALPHA, "blend_dst_inv_src_alpha"},
    };
    bool Passed = true;
    for (const auto &Case : Cases)
    {
        D3D11_BLEND_DESC Desc = {};
        // Keep alpha source-only so only the RGB equation can require destination data.
        Desc.RenderTarget[0] = {TRUE, Case.Source, Case.Destination, D3D11_BLEND_OP_ADD,
            D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        ID3D11BlendState *Blend = NULL;
        if (!Check(State, State.Device->CreateBlendState(&Desc, &Blend), Case.Stage))
            return false;
        State.Context->ClearRenderTargetView(State.Target, Case.Mode == DrawBlendSource ? Black : White);
        Draw(State, Case.Mode, NULL, Blend, Half);
        if (!Verify(State, State.Canvas, Case.Mode, Case.Stage))
            Passed = false;
        Release(Blend);
    }
    return Passed;
}

bool VerifyChannelBlendFormats(TestState &State)
{
    const struct
    {
        DXGI_FORMAT Format;
        DWORD ChannelPixel, AlphaPixel;
        const char *ChannelStage, *AlphaStage;
    } Cases[] = {
        {DXGI_FORMAT_B8G8R8A8_UNORM,      0x804080bf, 0xff808080, "channel_blend_bgra8",      "alpha_blend_bgra8"},
        {DXGI_FORMAT_R8G8B8A8_UNORM,      0x80bf8040, 0xff808080, "channel_blend_rgba8",      "alpha_blend_rgba8"},
        {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, 0x8089bce1, 0xffbcbcbc, "channel_blend_bgra8_srgb", "alpha_blend_bgra8_srgb"},
        {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0x80e1bc89, 0xffbcbcbc, "channel_blend_rgba8_srgb", "alpha_blend_rgba8_srgb"},
        {DXGI_FORMAT_B8G8R8X8_UNORM,      0x004080bf, 0x00808080, "channel_blend_bgrx8",      "alpha_blend_bgrx8"},
        {DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, 0x0089bce1, 0x00bcbcbc, "channel_blend_bgrx8_srgb", "alpha_blend_bgrx8_srgb"},
    };
    D3D11_BLEND_DESC BlendDesc = {};
    BlendDesc.RenderTarget[0] = {TRUE, D3D11_BLEND_ZERO, D3D11_BLEND_BLEND_FACTOR,
        D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
        D3D11_COLOR_WRITE_ENABLE_ALL};
    ID3D11BlendState *Blend = NULL;
    if (!Check(State, State.Device->CreateBlendState(&BlendDesc, &Blend), "channel_blend_state"))
        return false;
    BlendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_ALPHA;
    BlendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
    ID3D11BlendState *OpaqueBlend = NULL;
    if (!Check(State, State.Device->CreateBlendState(&BlendDesc, &OpaqueBlend), "opaque_blend_state"))
    {
        Release(Blend);
        return false;
    }
    const FLOAT White[4] = {1, 1, 1, 1};
    const FLOAT TransparentBlack[4] = {0, 0, 0, 0};
    const FLOAT Coverage[4] = {0.25f, 0.5f, 0.75f, 1};
    const DWORD OpaqueWhite = 0x00ffffff;
    bool Passed = true;
    for (const auto &Case : Cases)
    {
        D3D11_TEXTURE2D_DESC Desc = {};
        Desc.Width = Width;
        Desc.Height = Height;
        Desc.MipLevels = Desc.ArraySize = Desc.SampleDesc.Count = 1;
        Desc.Format = Case.Format;
        Desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ID3D11Texture2D *Canvas = NULL, *Staging = NULL;
        ID3D11RenderTargetView *Target = NULL;
        bool Ready = Check(State, State.Device->CreateTexture2D(&Desc, NULL, &Canvas), Case.ChannelStage) &&
            Check(State, State.Device->CreateRenderTargetView(Canvas, NULL, &Target), Case.ChannelStage);
        Desc.Usage = D3D11_USAGE_STAGING;
        Desc.BindFlags = 0;
        Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (Ready && Check(State, State.Device->CreateTexture2D(&Desc, NULL, &Staging), Case.ChannelStage))
        {
            const bool Opaque = Case.Format == DXGI_FORMAT_B8G8R8X8_UNORM ||
                Case.Format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
            const DWORD Mask = Opaque ? 0x00ffffff : 0xffffffff;
            State.Context->ClearRenderTargetView(Target, White);
            Draw(State, DrawBlendDestination, NULL, Blend, Coverage, Target);
            if (!Verify(State, Canvas, DrawBlendDestination, Case.ChannelStage, Staging, &Case.ChannelPixel, Mask))
                Passed = false;
            State.Context->ClearRenderTargetView(Target, White);
            Draw(State, DrawAlphaBlend, NULL, NULL, NULL, Target);
            if (!Verify(State, Canvas, DrawAlphaBlend, Case.AlphaStage, Staging, &Case.AlphaPixel, Mask))
                Passed = false;
            if (Opaque)
            {
                State.Context->ClearRenderTargetView(Target, TransparentBlack);
                Draw(State, DrawBlendSource, NULL, OpaqueBlend, NULL, Target);
                const char *Stage = Case.Format == DXGI_FORMAT_B8G8R8X8_UNORM
                    ? "dst_alpha_bgrx8" : "dst_alpha_bgrx8_srgb";
                if (!Verify(State, Canvas, DrawBlendSource, Stage, Staging, &OpaqueWhite, Mask))
                    Passed = false;
            }
        }
        else
        {
            Passed = false;
        }
        Release(Target);
        Release(Staging);
        Release(Canvas);
    }
    Release(OpaqueBlend);
    Release(Blend);
    return Passed;
}

bool VerifyDualSourceBlend(TestState &State)
{
    const struct
    {
        D3D11_BLEND SrcAlpha, DestColor, DestAlpha;
        DWORD Pixel;
        const char *Stage;
    } Cases[] = {
        {D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC1_COLOR, D3D11_BLEND_INV_SRC1_ALPHA, 0xff4080bf, "dual_source_inverse"},
        {D3D11_BLEND_ZERO, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_SRC1_ALPHA, 0x80bf8040, "dual_source_direct"},
        {D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, 0xff808080, "single_source_after_dual"},
    };
    const FLOAT White[4] = {1, 1, 1, 1};
    bool Passed = true;
    for (const auto &Case : Cases)
    {
        D3D11_BLEND_DESC Desc = {};
        Desc.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, Case.DestColor, D3D11_BLEND_OP_ADD,
            Case.SrcAlpha, Case.DestAlpha, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        ID3D11BlendState *Blend = NULL;
        if (!Check(State, State.Device->CreateBlendState(&Desc, &Blend), Case.Stage))
            return false;
        State.Context->ClearRenderTargetView(State.Target, White);
        Draw(State, DrawBlendDestination, NULL, Blend, NULL, NULL, State.DualSource);
        if (!Verify(State, State.Canvas, DrawBlendDestination, Case.Stage, NULL, &Case.Pixel))
            Passed = false;
        Release(Blend);
    }
    return Passed;
}

bool VerifyDepthBinding(TestState &State)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    Desc.Width = Width; Desc.Height = Height;
    Desc.MipLevels = Desc.ArraySize = Desc.SampleDesc.Count = 1;
    Desc.Format = DXGI_FORMAT_D32_FLOAT;
    Desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (!Check(State, State.Device->CreateTexture2D(&Desc, NULL, &State.Depth), "depth_texture") ||
        !Check(State, State.Device->CreateDepthStencilView(State.Depth, NULL, &State.DepthView), "depth_view")) return false;

    FLOAT Clear[4];
    Color(Clear, Background);
    State.Context->OMSetDepthStencilState(NULL, 0);
    State.Context->ClearRenderTargetView(State.Target, Clear);
    State.Context->ClearDepthStencilView(State.DepthView, D3D11_CLEAR_DEPTH, 0, 0);
    Draw(State, DrawSolid, State.DepthView);
    if (!Verify(State, State.Canvas, DrawClear, "depth_bound_reject")) return false;
    State.Context->ClearDepthStencilView(State.DepthView, D3D11_CLEAR_DEPTH, 1, 0);
    Draw(State, DrawSolid, State.DepthView);
    if (!Verify(State, State.Canvas, DrawSolid, "depth_bound_accept")) return false;
    State.Context->ClearRenderTargetView(State.Target, Clear);
    Draw(State, DrawSolid);
    return Verify(State, State.Canvas, DrawSolid, "depth_detached");
}

template<class T> void CheckOcclusion(TestState &State, ID3D11Asynchronous *Query,
                                      T Expected, const char *Stage, UINT Flags = D3D11_ASYNC_GETDATA_DONOTFLUSH)
{
    DWORD Start = GetTickCount();
    HRESULT Status;
    do
    {
        Status = State.Context->GetData(Query, NULL, 0, Flags);
        if (Status != S_FALSE) break;
        Sleep(1);
    } while (GetTickCount() - Start < 5000);
    if (!Check(State, Status == S_FALSE ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : Status, Stage))
        return;

    T Actual = {};
    Status = State.Context->GetData(Query, &Actual, sizeof(Actual), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    if (!Check(State, Status == S_FALSE ? E_UNEXPECTED : Status, Stage))
        return;
    ++State.Checks;
    ok(Actual == Expected, "%s: got %I64u, expected %I64u\n", Stage, UINT64(Actual), UINT64(Expected));
    if (Actual != Expected) ++State.Failures;
    Log("DWM_RENDER_OCCLUSION stage=%s actual=%I64u expected=%I64u\n", Stage, UINT64(Actual), UINT64(Expected));
}

bool VerifyOcclusion(TestState &State)
{
    ID3D11Query *Outer = NULL, *Inner = NULL;
    ID3D11Predicate *Predicate = NULL;
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION, 0};
    const UINT Failures = State.Failures;

    if (Check(State, State.Device->CreateQuery(&Desc, &Outer), "occlusion_outer") &&
        Check(State, State.Device->CreateQuery(&Desc, &Inner), "occlusion_inner"))
    {
        Desc.Query = D3D11_QUERY_OCCLUSION_PREDICATE;
        if (Check(State, State.Device->CreatePredicate(&Desc, &Predicate), "occlusion_predicate"))
        {
            State.Context->Begin(Outer);
            State.Context->Begin(Predicate);
            State.Context->ClearDepthStencilView(State.DepthView, D3D11_CLEAR_DEPTH, 0, 0);
            Draw(State, DrawSolid, State.DepthView);
            Draw(State, DrawEmptyScissor);
            State.Context->End(Predicate);
            State.Context->Flush();

            State.Context->Begin(Inner);
            Draw(State, DrawScissor);
            State.Context->End(Inner);
            State.Context->ClearDepthStencilView(State.DepthView, D3D11_CLEAR_DEPTH, 1, 0);
            Draw(State, DrawSolid, State.DepthView);
            State.Context->End(Outer);
            State.Context->Flush();

            const UINT64 ClippedSamples = (Width - 37 - 53) * (Height - 29 - 41);
            CheckOcclusion(State, Inner, ClippedSamples, "occlusion_scissor");
            CheckOcclusion(State, Predicate, FALSE, "occlusion_rejected");
            CheckOcclusion(State, Outer, ClippedSamples + Width * Height, "occlusion_overlap_batches");

            State.Context->Begin(Predicate);
            Draw(State, DrawScissor);
            State.Context->End(Predicate);
            State.Context->Begin(Inner);
            State.Context->End(Inner);
            State.Context->Flush();
            CheckOcclusion(State, Predicate, TRUE, "occlusion_visible");
            CheckOcclusion(State, Inner, UINT64(0), "occlusion_empty");

            const RECT Pixel = {40, 40, 41, 41};
            State.Context->RSSetScissorRects(1, &Pixel);
            State.Context->Begin(Outer);
            for (UINT I = 0; I < 17; ++I)
                State.Context->Draw(4, 0);
            State.Context->End(Outer);
            CheckOcclusion(State, Outer, UINT64(17), "occlusion_page_rollover", 0);
        }
    }

    Release(Predicate);
    Release(Inner);
    Release(Outer);
    return State.Failures == Failures;
}

bool CreateResources(TestState &State)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    Desc.Width = Width; Desc.Height = Height;
    Desc.MipLevels = Desc.ArraySize = Desc.SampleDesc.Count = 1;
    Desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (!Check(State, State.Device->CreateTexture2D(&Desc, NULL, &State.Canvas), "canvas") ||
        !Check(State, State.Device->CreateRenderTargetView(State.Canvas, NULL, &State.Target), "target")) return false;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Desc.BindFlags = 0;
    if (!Check(State, State.Device->CreateTexture2D(&Desc, NULL, &State.Staging), "staging")) return false;
    DWORD *Pixels = static_cast<DWORD *>(HeapAlloc(GetProcessHeap(), 0, Width * Height * sizeof(DWORD)));
    if (!Pixels) return Check(State, E_OUTOFMEMORY, "source_pixels");
    for (UINT Y = 0; Y < Height; ++Y)
        for (UINT X = 0; X < Width; ++X) Pixels[Y * Width + X] = Expected(DrawCopy, X, Y);
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.CPUAccessFlags = 0;
    Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA Initial = {Pixels, Width * sizeof(DWORD), 0};
    HRESULT Status = State.Device->CreateTexture2D(&Desc, &Initial, &State.Source);
    HeapFree(GetProcessHeap(), 0, Pixels);
    if (!Check(State, Status, "source_upload") ||
        !Check(State, State.Device->CreateShaderResourceView(State.Source, NULL, &State.SourceView), "source_view")) return false;
    D3D11_BUFFER_DESC Buffer = {};
    Buffer.ByteWidth = sizeof(DwmD3dConstants);
    Buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_RASTERIZER_DESC Rasterizer = {};
    Rasterizer.FillMode = D3D11_FILL_SOLID;
    Rasterizer.CullMode = D3D11_CULL_NONE;
    Rasterizer.DepthClipEnable = Rasterizer.ScissorEnable = TRUE;
    D3D11_SAMPLER_DESC Sampler = {};
    Sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    Sampler.AddressU = Sampler.AddressV = Sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    Sampler.MaxLOD = D3D11_FLOAT32_MAX;
    Sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    D3D11_BLEND_DESC Blend = {};
    Blend.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
        D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_BLEND_DESC ReplaceBlend = {};
    ReplaceBlend.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
        D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    D3D11_QUERY_DESC Query = {D3D11_QUERY_EVENT, 0};
    return Check(State, State.Device->CreateBuffer(&Buffer, NULL, &State.Buffer), "constant_buffer") &&
        Check(State, State.Device->CreateRasterizerState(&Rasterizer, &State.Rasterizer), "rasterizer") &&
        Check(State, State.Device->CreateSamplerState(&Sampler, &State.Sampler), "sampler") &&
        Check(State, State.Device->CreateBlendState(&Blend, &State.Blend), "blend_state") &&
        Check(State, State.Device->CreateBlendState(&ReplaceBlend, &State.ReplaceBlend), "replace_blend_state") &&
        Check(State, State.Device->CreateQuery(&Query, &State.Completion), "completion_query");
}

bool CreateShaders(TestState &State)
{
    typedef HRESULT (WINAPI *CompileProc)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *,
        ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
    CompileProc Compile = reinterpret_cast<CompileProc>(GetProcAddress(State.Compiler, "D3DCompile"));
    if (!Compile) return Check(State, E_NOINTERFACE, "compiler_export");
    const char *Entries[] = {"QuadVS", "SolidPS", "CopyPS", "ShadowPS", "DualSourcePS"};
    ID3D11PixelShader **PixelShaders[] = {&State.Solid, &State.Copy, &State.Shadow, &State.DualSource};
    for (UINT Index = 0; Index < ARRAYSIZE(Entries); ++Index)
    {
        ID3DBlob *Code = NULL, *Errors = NULL;
        const bool DualSource = Index + 1 == ARRAYSIZE(Entries);
        const char *Source = DualSource ? DualSourceShader : DwmD3dShaderSource;
        const SIZE_T Size = DualSource ? sizeof(DualSourceShader) : sizeof(DwmD3dShaderSource);
        HRESULT Status = Compile(Source, Size - 1, "DwmCompositor", NULL, NULL,
            Entries[Index], Index ? "ps_4_0" : "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &Code, &Errors);
        if (FAILED(Status) && Errors) Log("DWM_RENDER_SHADER_ERROR %s\n", static_cast<const char *>(Errors->GetBufferPointer()));
        Release(Errors);
        if (SUCCEEDED(Status))
        {
            if (!Index) Status = State.Device->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &State.Vertex);
            else Status = State.Device->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, PixelShaders[Index - 1]);
        }
        Release(Code);
        if (!Check(State, Status, Entries[Index])) return false;
    }
    return true;
}

void Profile(TestState &State, bool Start)
{
    if (Start)
    {
        State.Profiler = LoadLibraryW(L"dwmprof.dll");
        if (!State.Profiler) { Log("DWM_RENDER_PROFILE unavailable=%lu\n", GetLastError()); return; }
        typedef HRESULT (WINAPI *StartProc)(ULONG *);
        StartProc Begin = reinterpret_cast<StartProc>(GetProcAddress(State.Profiler, "DwmProfileStartCapture"));
        State.StopProfile = reinterpret_cast<decltype(State.StopProfile)>(GetProcAddress(State.Profiler, "DwmProfileStopCapture"));
        if (Begin && State.StopProfile)
        {
            HRESULT Status = Begin(&State.Session);
            Log("DWM_RENDER_PROFILE start=%08lx session=%lu\n", Status, State.Session);
            ok(SUCCEEDED(Status), "DwmProfileStartCapture failed, hr %#lx\n", Status);
            if (FAILED(Status)) State.Session = 0;
        }
        return;
    }
    if (!State.Session) return;
    DPT_SNAPSHOT Snapshot = {};
    HRESULT Status = State.StopProfile(State.Session, &Snapshot, sizeof(Snapshot));
    State.Session = 0;
    Log("DWM_RENDER_PROFILE stop=%08lx available=%lx\n", Status, Snapshot.Available);
    if (FAILED(Status)) return;
    for (ULONG Domain = 0; Domain < 3; ++Domain)
    {
        Log("DWM_RENDER_DOMAIN id=%lu status=%08lx pid=%lu frequency=%I64u\n",
            Domain, Snapshot.Status[Domain], Snapshot.Domain[Domain].ProcessId, Snapshot.Domain[Domain].Frequency);
        if (!(Snapshot.Available & (1 << Domain))) continue;
        for (ULONG Metric = 0; Metric < DPT_METRIC_COUNT; ++Metric)
        {
            const DPT_COUNTER &Counter = Snapshot.Domain[Domain].Counter[Metric];
            if (!Counter.Entered) continue;
            Log("DWM_RENDER_COUNTER domain=%lu stage=%s entered=%I64u completed=%I64u failed=%I64u ticks=%I64u max=%I64u\n",
                Domain, DptMetricName(Metric), Counter.Entered, Counter.Completed, Counter.Failed, Counter.Ticks, Counter.MaxTicks);
        }
    }
}

bool Run(TestState &State)
{
    State.Runtime = LoadLibraryW(L"d3d11.dll");
    if (!State.Runtime) return Check(State, HRESULT_FROM_WIN32(GetLastError()), "runtime_load");
    State.Compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    if (!State.Compiler) return Check(State, HRESULT_FROM_WIN32(GetLastError()), "compiler_load");
    typedef HRESULT (WINAPI *CreateProc)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL *, UINT, UINT, const DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **,
        ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    CreateProc Create = reinterpret_cast<CreateProc>(GetProcAddress(State.Runtime, "D3D11CreateDeviceAndSwapChain"));
    if (!Create) return Check(State, E_NOINTERFACE, "create_export");
    WNDCLASSW WindowClass = {};
    WindowClass.lpfnWndProc = DefWindowProcW;
    WindowClass.hInstance = GetModuleHandleW(NULL);
    WindowClass.lpszClassName = WindowClassName;
    State.WindowClass = RegisterClassW(&WindowClass);
    if (!State.WindowClass) return Check(State, HRESULT_FROM_WIN32(GetLastError()), "window_class");
    RECT Bounds = {0, 0, Width, Height};
    AdjustWindowRect(&Bounds, WS_OVERLAPPEDWINDOW, FALSE);
    State.Window = CreateWindowW(WindowClassName, L"DWM pixel regression", WS_OVERLAPPEDWINDOW,
        16, 16, Bounds.right - Bounds.left, Bounds.bottom - Bounds.top, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!State.Window) return Check(State, HRESULT_FROM_WIN32(GetLastError()), "window");
    DXGI_SWAP_CHAIN_DESC Desc = {};
    Desc.BufferDesc.Width = Width; Desc.BufferDesc.Height = Height;
    Desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Desc.BufferDesc.RefreshRate.Numerator = 60; Desc.BufferDesc.RefreshRate.Denominator = 1;
    Desc.SampleDesc.Count = 1;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Desc.BufferCount = 2;
    Desc.OutputWindow = State.Window;
    Desc.Windowed = TRUE;
    Desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    const D3D_FEATURE_LEVEL Levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL Level;
    if (!Check(State, Create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        Levels, ARRAYSIZE(Levels), D3D11_SDK_VERSION, &Desc, &State.SwapChain, &State.Device,
        &Level, &State.Context), "hardware_device")) return false;
    Log("DWM_RENDER_DEVICE feature=%x desktop=%dx%d client=%ux%u\n", Level,
        GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), Width, Height);
    if (!CreateResources(State) || !CreateShaders(State)) return false;
    Profile(State, true);
    ShowWindow(State.Window, SW_SHOWNOACTIVATE);
    UpdateWindow(State.Window);
    const char *Stages[] = {"clear", "solid_shader", "scissor", "wallpaper_sample"};
    for (UINT Mode = 0; Mode < ARRAYSIZE(Stages); ++Mode)
    {
        FLOAT Clear[4];
        Color(Clear, Background);
        State.Context->ClearRenderTargetView(State.Target, Clear);
        if (Mode) Draw(State, Mode);
        if (!Verify(State, State.Canvas, Mode, Stages[Mode])) return false;
        for (UINT Frame = 0; Frame < 3; ++Frame)
        {
            ID3D11Texture2D *BackBuffer = NULL;
            if (!Check(State, State.SwapChain->GetBuffer(0, IID_ID3D11Texture2D,
                reinterpret_cast<void **>(&BackBuffer)), "backbuffer")) return false;
            State.Context->CopyResource(BackBuffer, State.Canvas);
            bool Good = Verify(State, BackBuffer, Mode, "swapchain_copy");
            Release(BackBuffer);
            if (!Good) return false;
            HRESULT Status = State.SwapChain->Present(1, 0);
            ok(Status == S_OK, "Present returned %#lx\n", Status);
            if (Status != S_OK)
            {
                ++State.Failures;
                Log("DWM_RENDER_ERROR stage=present status=%08lx\n", Status);
                return false;
            }
            ++State.Presents;
            DWORD Start = GetTickCount();
            do
            {
                MSG Message;
                while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&Message);
                    DispatchMessageW(&Message);
                }
                Sleep(10);
            } while (GetTickCount() - Start < 200);
        }
    }
    const bool ShadowOk = VerifyShadow(State);
    const bool BlendFactorsOk = VerifyBlendFactors(State);
    const bool ChannelBlendOk = VerifyChannelBlendFormats(State);
    const bool DualSourceOk = VerifyDualSourceBlend(State);
    return VerifyDepthBinding(State) && VerifyOcclusion(State) && ShadowOk && BlendFactorsOk &&
        ChannelBlendOk && DualSourceOk;
}
}

START_TEST(dwm_render)
{
    TestState State = {};
    Log("DWM_RENDER_BEGIN physical_display=unverified\n");
    bool Complete = Run(State);
    Profile(State, false);
    if (State.Context) { State.Context->ClearState(); State.Context->Flush(); }
    Release(State.Completion); Release(State.Sampler); Release(State.Rasterizer);
    Release(State.ReplaceBlend); Release(State.Blend); Release(State.Shadow); Release(State.DualSource);
    Release(State.Buffer); Release(State.Copy); Release(State.Solid); Release(State.Vertex);
    Release(State.SourceView); Release(State.Target);
    Release(State.DepthView); Release(State.Depth);
    Release(State.Source); Release(State.Staging); Release(State.Canvas);
    Release(State.SwapChain); Release(State.Context); Release(State.Device);
    if (State.Window) DestroyWindow(State.Window);
    if (State.WindowClass) UnregisterClassW(WindowClassName, GetModuleHandleW(NULL));
    if (State.Profiler) FreeLibrary(State.Profiler);
    if (State.Compiler) FreeLibrary(State.Compiler);
    if (State.Runtime) FreeLibrary(State.Runtime);
    Log("DWM_RENDER_END complete=%u failures=%u pixel_checks=%u presents=%u physical_display=unverified\n",
        Complete, State.Failures, State.Checks, State.Presents);
}
