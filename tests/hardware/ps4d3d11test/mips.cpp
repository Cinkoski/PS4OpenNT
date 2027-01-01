/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Layouts of mips and slices that a feature level 10 program uses
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The edges are neither powers of two nor multiples of a tile, so that the padded pitch
 * differs from the width on every level. Each texel names its place, level and slice.
 */
#include "test.h"
#include <math.h>

enum { EDGE_X = 40, EDGE_Y = 24, LEVELS = 6, SLICES = 3 };

static UINT Level(UINT Edge, UINT Mip) { return Edge >> Mip ? Edge >> Mip : 1; }

/* Name the format or the variant in the message of a failed case. */
static void Blame(Test &T, const char *Format, const char *What)
{
    char Old[sizeof(T.Message)];

    if (T.Status != 1)
        return;
    strcpy(Old, T.Message);
    _snprintf(T.Message, sizeof(T.Message) - 1, "%s, %s: %s", Format, What, Old);
}

static void Cover(Test &T)
{
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

/* Four integers in b0 of the pixel shader. */
static void Set(Test &T, UINT a, UINT b, UINT c, UINT d)
{
    const UINT Values[4] = {a, b, c, d};
    ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));

    if (!T.Bad())
        T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
}

/* A target of integers and a full viewport for it. */
static ID3D11Texture2D *Target(Test &T, DXGI_FORMAT Format, UINT Width, UINT Height)
{
    ID3D11Texture2D *Texture = T.Texture(Format, Width, Height, 1, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *View = T.Rtv(Texture);

    if (!T.Bad())
    {
        T.Ctx->OMSetRenderTargets(1, &View, NULL);
        T.Viewport(0, 0, (float)Width, (float)Height);
    }
    return Texture;
}

static ID3D11ShaderResourceView *ArraySrv(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT First, UINT Count,
                                          UINT Slices)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    Desc.Texture2DArray.MostDetailedMip = First;
    Desc.Texture2DArray.MipLevels = Count;
    Desc.Texture2DArray.ArraySize = Slices;
    return T.Srv(Texture, &Desc);
}

/* -------------------------------------------------------- depth-stencil -- */

static const struct DepthFormat
{
    DXGI_FORMAT Typeless, Dsv, Depth, Stencil;
    UINT Bytes;
    const char *Name;
} DepthFormats[] =
{
    {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_UNKNOWN, 2, "D16_UNORM"},
    {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN, 4, "D32_FLOAT"},
    {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
     DXGI_FORMAT_X24_TYPELESS_G8_UINT, 4, "D24_UNORM_S8_UINT"},
    {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
     DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, 8, "D32_FLOAT_S8X24_UINT"},
};

struct DepthTexel
{
    float d;
    UINT s;
};

enum { CELL = 5, DEPTH_BIND = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE };

/* Every other level is only cleared. The others get a depth per texel and a stencil per cell. */
static bool Drawn(UINT Mip, UINT Slice) { return ((Mip + Slice) & 1) == 0; }

static DepthTexel DrawnTexel(UINT Mip, UINT Slice, UINT x, UINT y)
{
    const DepthTexel Result = {((x + y * 13 + Mip * 37 + Slice * 59) & 255) / 256.0f,
                               (x / CELL + y / CELL * 9 + Mip * 31 + Slice * 11 + 1) & 255};
    return Result;
}

static DepthTexel ClearedTexel(UINT Mip, UINT Slice)
{
    const DepthTexel Result = {((Mip * 37 + Slice * 59 + 5) & 255) / 256.0f, (Mip * 31 + Slice * 11 + 100) & 255};
    return Result;
}

static ID3D11DepthStencilView *DepthView(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT Mip, UINT Slice)
{
    D3D11_DEPTH_STENCIL_VIEW_DESC Desc = {};
    ID3D11DepthStencilView *View = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    Desc.Texture2DArray.MipSlice = Mip;
    Desc.Texture2DArray.FirstArraySlice = Slice;
    Desc.Texture2DArray.ArraySize = 1;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilView(Texture, &Desc, &View), "CreateDepthStencilView"))
        return NULL;
    T.Own(View);
    return View;
}

static void DrawDepth(Test &T, const DepthFormat &F, ID3D11Texture2D *Texture, UINT Slices)
{
    const bool Stencil = F.Stencil != DXGI_FORMAT_UNKNOWN;
    ID3D11DepthStencilView *Views[LEVELS * SLICES];
    ID3D11DepthStencilState *Always = NULL;
    D3D11_DEPTH_STENCIL_DESC Desc = {};

    Desc.DepthEnable = TRUE;
    Desc.StencilEnable = Stencil;
    Desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    Desc.DepthFunc = D3D11_COMPARISON_ALWAYS;
    Desc.StencilReadMask = Desc.StencilWriteMask = 0xff;
    Desc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    Desc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    Desc.FrontFace.StencilFailOp = Desc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    Desc.BackFace = Desc.FrontFace;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &Always), "CreateDepthStencilState"))
        return;
    T.Own(Always);
    for (UINT n = 0; n < LEVELS * Slices; ++n)
    {
        const DepthTexel Clear = ClearedTexel(n % LEVELS, n / LEVELS);

        Views[n] = DepthView(T, Texture, F.Dsv, n % LEVELS, n / LEVELS);
        if (T.Bad())
            return;
        T.Ctx->ClearDepthStencilView(Views[n], D3D11_CLEAR_DEPTH | (Stencil ? D3D11_CLEAR_STENCIL : 0), Clear.d,
                                     (UINT8)Clear.s);
    }
    Cover(T);
    T.Cull(D3D11_CULL_NONE, true);
    T.Ps("cbuffer C : register(b0) { uint4 v; };\n"
         "float main(float4 p : SV_Position) : SV_Depth { uint2 i = p.xy;\n"
         "  return ((i.x + i.y * 13 + v.x * 37 + v.y * 59) & 255) / 256.0; }\n");
    for (UINT n = 0; n < LEVELS * Slices && !T.Bad(); ++n)
    {
        const UINT Mip = n % LEVELS, Slice = n / LEVELS, Width = Level(EDGE_X, Mip), Height = Level(EDGE_Y, Mip);

        if (!Drawn(Mip, Slice))
            continue;
        Set(T, Mip, Slice, 0, 0);
        T.Ctx->OMSetRenderTargets(0, NULL, Views[n]);
        T.Viewport(0, 0, (float)Width, (float)Height);
        for (UINT y = 0; y < Height; y += CELL)
            for (UINT x = 0; x < Width; x += CELL)
            {
                const D3D11_RECT Cell = {(LONG)x, (LONG)y, (LONG)x + CELL, (LONG)y + CELL};
                T.Ctx->RSSetScissorRects(1, &Cell);
                T.Ctx->OMSetDepthStencilState(Always, DrawnTexel(Mip, Slice, x, y).s);
                T.Draw(3);
            }
    }
    T.Ctx->OMSetRenderTargets(0, NULL, NULL);
    T.Ctx->OMSetDepthStencilState(NULL, 0);
    T.Cull(D3D11_CULL_NONE);
}

typedef DepthTexel (*DEPTH_PATTERN)(UINT Mip, UINT Slice, UINT x, UINT y);

static DepthTexel DrawPattern(UINT Mip, UINT Slice, UINT x, UINT y)
{
    return Drawn(Mip, Slice) ? DrawnTexel(Mip, Slice, x, y) : ClearedTexel(Mip, Slice);
}

/* Uploads can also give each texel a stencil of its own. */
static DepthTexel UploadPattern(UINT Mip, UINT Slice, UINT x, UINT y)
{
    const DepthTexel Result = {((x * 3 + y * 17 + Mip * 41 + Slice * 67) & 255) / 256.0f,
                               (x * 5 + y * 29 + Mip * 23 + Slice * 71 + 9) & 255};
    return Result;
}

static void ExpectDepth(Test &T, bool Stencil, const DepthTexel &Got, DEPTH_PATTERN Pattern, UINT Mip, UINT Slice,
                        UINT x, UINT y)
{
    const DepthTexel Want = Pattern(Mip, Slice, x, y);

    if (!(fabs(Got.d - Want.d) <= 1e-4f) || (Stencil && Got.s != Want.s))
        T.Fail("mip %u slice %u texel (%u,%u) has depth %g and stencil 0x%02x, expected %g and 0x%02x", Mip, Slice, x, y,
               Got.d, Stencil ? Got.s : 0, Want.d, Stencil ? Want.s : 0);
}

/* Read all levels and slices with a shader, through one view of all levels or one per level. */
static void ShadeDepth(Test &T, const DepthFormat &F, ID3D11Texture2D *Texture, UINT Slices, bool AllLevels,
                       DEPTH_PATTERN Pattern)
{
    const bool Stencil = F.Stencil != DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32G32_UINT, EDGE_X, EDGE_Y * Slices);

    Cover(T);
    T.Ps("Texture2DArray d : register(t0); Texture2DArray<uint4> s : register(t1);\n"
         "cbuffer C : register(b0) { uint4 v; };\n"
         "uint2 main(float4 p : SV_Position) : SV_Target { uint4 i = uint4(p.x, (uint)p.y % 24, (uint)p.y / 24, v.x);\n"
         "  return uint2(asuint(d.Load(i).x), s.Load(i).y); }\n");
    for (UINT Mip = 0; Mip < LEVELS && !T.Bad(); ++Mip)
    {
        ID3D11ShaderResourceView *Views[2] = {};

        if (Mip == 0 || !AllLevels)
        {
            Views[0] = ArraySrv(T, Texture, F.Depth, AllLevels ? 0 : Mip, AllLevels ? LEVELS : 1, Slices);
            if (Stencil)
                Views[1] = ArraySrv(T, Texture, F.Stencil, AllLevels ? 0 : Mip, AllLevels ? LEVELS : 1, Slices);
            if (T.Bad())
                return;
            T.Ctx->PSSetShaderResources(0, 2, Views);
        }
        Set(T, AllLevels ? Mip : 0, 0, 0, 0);
        T.Draw(3);
        const DepthTexel *Got = (const DepthTexel *)T.ReadTexels(Result, 0, EDGE_X, EDGE_Y * Slices, 1, sizeof(*Got));
        for (UINT Slice = 0; Slice < Slices; ++Slice)
            for (UINT y = 0; y < Level(EDGE_Y, Mip); ++y)
                for (UINT x = 0; x < Level(EDGE_X, Mip) && !T.Bad(); ++x)
                    ExpectDepth(T, Stencil, Got[(Slice * EDGE_Y + y) * EDGE_X + x], Pattern, Mip, Slice, x, y);
    }
    ID3D11ShaderResourceView *None[2] = {};
    T.Ctx->PSSetShaderResources(0, 2, None);
}

template <bool AllLevels> static void DepthMips(Test &T)
{
    for (UINT i = 0; i < ARRAYSIZE(DepthFormats) * 2 && !T.Bad(); ++i)
    {
        const DepthFormat &F = DepthFormats[i / 2];
        const UINT Slices = i % 2 ? (UINT)SLICES : 1;
        ID3D11Texture2D *Texture = T.Mips(F.Typeless, EDGE_X, EDGE_Y, LEVELS, Slices, DEPTH_BIND);

        DrawDepth(T, F, Texture, Slices);
        ShadeDepth(T, F, Texture, Slices, AllLevels, DrawPattern);
        Blame(T, F.Name, i % 2 ? "array" : "single image");
    }
}

/* An array without mips is what a cascaded shadow map uses. */
static void DepthArray(Test &T)
{
    enum { COUNT = 4 };

    for (UINT i = 0; i < ARRAYSIZE(DepthFormats) && !T.Bad(); ++i)
    {
        const DepthFormat &F = DepthFormats[i];
        const bool Stencil = F.Stencil != DXGI_FORMAT_UNKNOWN;
        ID3D11Texture2D *Texture = T.Mips(F.Typeless, EDGE_X, EDGE_Y, 1, COUNT, DEPTH_BIND);
        ID3D11ShaderResourceView *Views[2] = {}, *None[2] = {};

        for (UINT Slice = 0; Slice < COUNT; ++Slice)
        {
            ID3D11DepthStencilView *View = DepthView(T, Texture, F.Dsv, 0, Slice);
            const DepthTexel Clear = ClearedTexel(0, Slice);
            if (!T.Bad())
                T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH | (Stencil ? D3D11_CLEAR_STENCIL : 0), Clear.d,
                                             (UINT8)Clear.s);
        }
        ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32G32_UINT, EDGE_X, EDGE_Y * COUNT);
        Cover(T);
        T.Ps("Texture2DArray d : register(t0); Texture2DArray<uint4> s : register(t1);\n"
             "uint2 main(float4 p : SV_Position) : SV_Target { uint4 i = uint4(p.x, (uint)p.y % 24, (uint)p.y / 24, 0);\n"
             "  return uint2(asuint(d.Load(i).x), s.Load(i).y); }\n");
        Views[0] = ArraySrv(T, Texture, F.Depth, 0, 1, COUNT);
        if (Stencil)
            Views[1] = ArraySrv(T, Texture, F.Stencil, 0, 1, COUNT);
        if (!T.Bad())
            T.Ctx->PSSetShaderResources(0, 2, Views);
        T.Draw(3);
        const DepthTexel *Got = (const DepthTexel *)T.ReadTexels(Result, 0, EDGE_X, EDGE_Y * COUNT, 1, sizeof(*Got));
        for (UINT t = 0; t < EDGE_X * EDGE_Y * COUNT && !T.Bad(); ++t)
        {
            const DepthTexel Want = ClearedTexel(0, t / EDGE_X / EDGE_Y);
            if (!(fabs(Got[t].d - Want.d) <= 1e-4f) || (Stencil && Got[t].s != Want.s))
                T.Fail("slice %u texel (%u,%u) has depth %g and stencil 0x%02x, expected %g and 0x%02x", t / EDGE_X / EDGE_Y,
                       t % EDGE_X, t / EDGE_X % EDGE_Y, Got[t].d, Stencil ? Got[t].s : 0, Want.d, Stencil ? Want.s : 0);
        }
        T.Ctx->PSSetShaderResources(0, 2, None);
        Blame(T, F.Name, "array");
    }
}

/* The shadow map of a point light: six faces, sampled by direction. */
static void DepthCube(Test &T)
{
    for (UINT i = 0; i < ARRAYSIZE(DepthFormats) && !T.Bad(); ++i)
    {
        const DepthFormat &F = DepthFormats[i];
        ID3D11Texture2D *Texture = T.Mips(F.Typeless, 24, 24, 1, 6, DEPTH_BIND, D3D11_RESOURCE_MISC_TEXTURECUBE);
        ID3D11SamplerState *Point = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
        D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};
        ID3D11ShaderResourceView *None = NULL;

        for (UINT Face = 0; Face < 6; ++Face)
        {
            ID3D11DepthStencilView *View = DepthView(T, Texture, F.Dsv, 0, Face);
            if (!T.Bad())
                T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH, (Face + 1) / 8.0f, 0);
        }
        ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32_UINT, 6, 1);
        Cover(T);
        T.Ps("TextureCube t : register(t0); SamplerState s : register(s0);\n"
             "uint main(float4 p : SV_Position) : SV_Target { uint f = p.x; float g = f & 1 ? -1 : 1;\n"
             "  float3 v = f < 2 ? float3(g, 0.3, 0.3) : f < 4 ? float3(0.3, g, 0.3) : float3(0.3, 0.3, g);\n"
             "  return asuint(t.SampleLevel(s, v, 0).x); }\n");
        Desc.Format = F.Depth;
        Desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        Desc.TextureCube.MipLevels = 1;
        ID3D11ShaderResourceView *View = T.Srv(Texture, &Desc);
        if (!T.Bad())
        {
            T.Ctx->PSSetShaderResources(0, 1, &View);
            T.Ctx->PSSetSamplers(0, 1, &Point);
        }
        T.Draw(3);
        const float *Got = (const float *)T.ReadTexels(Result, 0, 6, 1, 1, 4);
        for (UINT Face = 0; Face < 6 && !T.Bad(); ++Face)
            if (!(fabs(Got[Face] - (Face + 1) / 8.0f) <= 1e-4f))
                T.Fail("face %u has depth %g, expected %g", Face, Got[Face], (Face + 1) / 8.0f);
        T.Ctx->PSSetShaderResources(0, 1, &None);
        Blame(T, F.Name, "cube");
    }
}

static DepthTexel Unpack(const DepthFormat &F, const BYTE *Data)
{
    DepthTexel Result = {};
    UINT Word = 0;

    memcpy(&Word, Data, F.Bytes < 4 ? F.Bytes : 4);
    if (F.Bytes == 2)
        Result.d = Word / 65535.0f;
    else if (F.Dsv == DXGI_FORMAT_D24_UNORM_S8_UINT)
    {
        Result.d = (Word & 0xffffff) / 16777215.0f;
        Result.s = Word >> 24;
    }
    else
    {
        memcpy(&Result.d, &Word, 4);
        if (F.Bytes == 8)
            Result.s = Data[4];
    }
    return Result;
}

static void Pack(const DepthFormat &F, const DepthTexel &Texel, BYTE *Data)
{
    UINT Word;

    if (F.Bytes == 2)
        Word = (UINT)(Texel.d * 65535.0f + 0.5f);
    else if (F.Dsv == DXGI_FORMAT_D24_UNORM_S8_UINT)
        Word = (UINT)(Texel.d * 16777215.0 + 0.5) | Texel.s << 24;
    else
        memcpy(&Word, &Texel.d, 4);
    memcpy(Data, &Word, F.Bytes < 4 ? F.Bytes : 4);
    if (F.Bytes == 8)
    {
        memset(Data + 4, 0, 4);
        Data[4] = (BYTE)Texel.s;
    }
}

/* Copy all planes of a drawn texture, then read each level on the processor. */
static void DepthCopy(Test &T)
{
    for (UINT i = 0; i < ARRAYSIZE(DepthFormats) && !T.Bad(); ++i)
    {
        const DepthFormat &F = DepthFormats[i];
        ID3D11Texture2D *Texture = T.Mips(F.Typeless, EDGE_X, EDGE_Y, LEVELS, SLICES, DEPTH_BIND);
        ID3D11Texture2D *Copy = T.Mips(F.Typeless, EDGE_X, EDGE_Y, LEVELS, SLICES, DEPTH_BIND);

        DrawDepth(T, F, Texture, SLICES);
        if (!T.Bad())
            T.Ctx->CopyResource(Copy, Texture);
        for (UINT n = 0; n < LEVELS * SLICES && !T.Bad(); ++n)
        {
            const UINT Mip = n % LEVELS, Width = Level(EDGE_X, Mip), Height = Level(EDGE_Y, Mip);
            const BYTE *Got = (const BYTE *)T.ReadTexels(Copy, n, Width, Height, 1, F.Bytes);

            for (UINT t = 0; t < Width * Height && !T.Bad(); ++t)
                ExpectDepth(T, F.Stencil != DXGI_FORMAT_UNKNOWN, Unpack(F, Got + t * F.Bytes), DrawPattern, Mip, n / LEVELS,
                            t % Width, t / Width);
        }
        Blame(T, F.Name, "copy");
    }
}

/* Depth and stencil from the processor: initial data, and a staging texture. */
static void DepthUpload(Test &T)
{
    for (UINT i = 0; i < ARRAYSIZE(DepthFormats) * 2 && !T.Bad(); ++i)
    {
        const DepthFormat &F = DepthFormats[i / 2];
        D3D11_SUBRESOURCE_DATA Data[LEVELS * SLICES] = {};
        ID3D11Texture2D *Texture;

        for (UINT n = 0; n < ARRAYSIZE(Data); ++n)
        {
            const UINT Mip = n % LEVELS, Width = Level(EDGE_X, Mip), Height = Level(EDGE_Y, Mip);
            BYTE *Bytes = (BYTE *)T.Memory(Width * Height * F.Bytes);

            for (UINT t = 0; t < Width * Height; ++t)
                Pack(F, UploadPattern(Mip, n / LEVELS, t % Width, t / Width), Bytes + t * F.Bytes);
            Data[n].pSysMem = Bytes;
            Data[n].SysMemPitch = Width * F.Bytes;
        }
        Texture = T.Mips(F.Typeless, EDGE_X, EDGE_Y, LEVELS, SLICES, DEPTH_BIND, 0, i % 2 ? NULL : Data);
        if (i % 2)
        {
            const D3D11_TEXTURE2D_DESC Desc = {EDGE_X, EDGE_Y, LEVELS, SLICES, F.Typeless, {1, 0}, D3D11_USAGE_STAGING, 0,
                                               D3D11_CPU_ACCESS_WRITE, 0};
            ID3D11Texture2D *Staging = NULL;

            if (!T.Bad() && T.Check(T.Dev->CreateTexture2D(&Desc, Data, &Staging), "CreateTexture2D (staging)"))
            {
                T.Own(Staging);
                T.Ctx->CopyResource(Texture, Staging);
            }
        }
        ShadeDepth(T, F, Texture, SLICES, false, UploadPattern);
        Blame(T, F.Name, i % 2 ? "staging" : "initial data");
    }
}

/* -------------------------------------------------------- color textures -- */

/* One byte per level and slice: the red of an R8G8B8A8 texel or of a BC4 block. */
static UINT Code(UINT Mip, UINT Slice) { return Mip * 32 + Slice * 4 + 3; }

/* All levels of a texture in which each one has a single Code. Mip 0 is Edge texels wide. */
static D3D11_SUBRESOURCE_DATA *Solid(Test &T, bool Blocks, UINT Edge, UINT Levels, UINT Slices, UINT Depth = 1)
{
    D3D11_SUBRESOURCE_DATA *Data = (D3D11_SUBRESOURCE_DATA *)T.Memory(Levels * Slices * sizeof(*Data));

    for (UINT n = 0; n < Levels * Slices; ++n)
    {
        const UINT Size = Level(Edge, n % Levels), Units = Blocks ? (Size + 3) / 4 : Size, Bytes = Blocks ? 8 : 4;
        const UINT Count = Units * Units * Level(Depth, n % Levels), Red = Code(n % Levels, n / Levels);
        BYTE *Bits = (BYTE *)T.Memory(Count * Bytes);

        for (UINT u = 0; u < Count; ++u)
        {
            Bits[u * Bytes] = (BYTE)Red;
            if (Blocks)
                Bits[u * Bytes + 1] = (BYTE)Red;
        }
        Data[n].pSysMem = Bits;
        Data[n].SysMemPitch = Units * Bytes;
        Data[n].SysMemSlicePitch = Units * Units * Bytes;
    }
    return Data;
}

/* The clamp of the resource, in levels of the texture, holds for every view and dimension. */
static void ResourceMinLod(Test &T)
{
    static const struct
    {
        const char *Name;
        D3D11_SRV_DIMENSION Dimension;
        bool Blocks;
        UINT Slices, Misc;
        const char *Type, *At;
    } List[] =
    {
        {"R8G8B8A8 Texture2D", D3D11_SRV_DIMENSION_TEXTURE2D, false, 1, 0, "Texture2D", "float2(0.5, 0.5)"},
        {"BC4 Texture2D", D3D11_SRV_DIMENSION_TEXTURE2D, true, 1, 0, "Texture2D", "float2(0.5, 0.5)"},
        {"R8G8B8A8 Texture2DArray", D3D11_SRV_DIMENSION_TEXTURE2DARRAY, false, 3, 0, "Texture2DArray", "float3(0.5, 0.5, y)"},
        {"R8G8B8A8 TextureCube", D3D11_SRV_DIMENSION_TEXTURECUBE, false, 6, D3D11_RESOURCE_MISC_TEXTURECUBE, "TextureCube",
         "float3(y == 0, y == 2, y == 4) - float3(y == 1, y == 3, y == 5)"},
        {"R8G8B8A8 Texture3D", D3D11_SRV_DIMENSION_TEXTURE3D, false, 1, 0, "Texture3D", "float3(0.5, 0.5, 0.5)"},
    };
    /* The clamp and the first level of the view. The clamp of 0 shows that the views are right. */
    static const UINT Steps[][2] = {{0, 0}, {2, 0}, {3, 1}, {0, 0}};
    enum { EDGE = 16, COUNT = 5 };

    for (UINT i = 0; i < ARRAYSIZE(List) && !T.Bad(); ++i)
    {
        const DXGI_FORMAT Format = List[i].Blocks ? DXGI_FORMAT_BC4_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        const UINT Slices = List[i].Slices, Misc = List[i].Misc | D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
        ID3D11SamplerState *Point = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
        ID3D11Resource *Texture;
        char Source[512];

        if (List[i].Dimension == D3D11_SRV_DIMENSION_TEXTURE3D)
        {
            const D3D11_TEXTURE3D_DESC Desc =
                {EDGE, EDGE, EDGE, COUNT, Format, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, Misc};
            Texture = T.Texture3d(Desc, Solid(T, false, EDGE, COUNT, 1, EDGE));
        }
        else
            Texture = T.Mips(Format, EDGE, EDGE, COUNT, Slices, D3D11_BIND_SHADER_RESOURCE, Misc,
                             Solid(T, List[i].Blocks, EDGE, COUNT, Slices));
        ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32_UINT, COUNT, Slices);
        Cover(T);
        sprintf(Source, "%s t : register(t0); SamplerState s : register(s0);\n"
                "uint main(float4 p : SV_Position) : SV_Target { uint y = p.y;\n"
                "  return (uint)(t.SampleLevel(s, %s, (uint)p.x).x * 255 + 0.5); }\n", List[i].Type, List[i].At);
        T.Ps(Source);
        for (UINT Step = 0; Step < ARRAYSIZE(Steps) && !T.Bad(); ++Step)
        {
            const UINT Clamp = Steps[Step][0], First = Steps[Step][1];
            D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

            Desc.Format = Format;
            Desc.ViewDimension = List[i].Dimension;
            /* The first two fields are the same in all dimensions. */
            Desc.Texture2DArray.MostDetailedMip = First;
            Desc.Texture2DArray.MipLevels = COUNT - First;
            if (List[i].Dimension == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
                Desc.Texture2DArray.ArraySize = Slices;
            ID3D11ShaderResourceView *View = T.Srv(Texture, &Desc);
            if (T.Bad())
                break;
            T.Ctx->SetResourceMinLOD(Texture, (float)Clamp);
            T.Ctx->PSSetShaderResources(0, 1, &View);
            T.Ctx->PSSetSamplers(0, 1, &Point);
            T.Draw(3);
            const UINT *Got = (const UINT *)T.ReadTexels(Result, 0, COUNT, Slices, 1, 4);
            for (UINT t = 0; t < COUNT * Slices && !T.Bad(); ++t)
            {
                UINT Mip = t % COUNT + First;
                Mip = Mip < Clamp ? Clamp : Mip >= COUNT ? COUNT - 1 : Mip;
                if (Got[t] != Code(Mip, t / COUNT))
                    T.Fail("clamp %u, first mip %u, LOD %u, slice %u: got mip %d slice %d, expected mip %u", Clamp, First,
                           t % COUNT, t / COUNT, (int)(Got[t] / 32), (int)(Got[t] % 32) / 4, Mip);
            }
        }
        Blame(T, List[i].Name, "resource clamp");
    }
}

/* Draw all levels of an array and compare the Code of each one. */
static void ExpectSolid(Test &T, ID3D11Texture2D *Texture, UINT Edge, UINT Levels, UINT Slices, int Changed)
{
    ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32_UINT, Edge * Levels, Edge * Slices);
    ID3D11ShaderResourceView *View = T.Srv(Texture), *None = NULL;
    char Source[640];

    Cover(T);
    sprintf(Source, "%s t : register(t0);\n"
            "uint main(float4 p : SV_Position) : SV_Target { uint2 i = p.xy; uint m = i.x / %u;\n"
            "  uint2 c = min(i %% %u, (%u >> m) - 1);\n"
            "  return (uint)(t.Load(%s).x * 255 + 0.5); }\n", Slices > 1 ? "Texture2DArray" : "Texture2D", Edge, Edge, Edge,
            Slices > 1 ? "int4(c, i.y / 32, m)" : "int3(c, m)");
    T.Ps(Source);
    if (!T.Bad())
        T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);
    const UINT *Got = (const UINT *)T.ReadTexels(Result, 0, Edge * Levels, Edge * Slices, 1, 4);
    for (UINT t = 0; t < Edge * Levels * Edge * Slices && !T.Bad(); ++t)
    {
        const UINT x = t % (Edge * Levels), y = t / (Edge * Levels), Mip = x / Edge, Slice = y / Edge;
        const UINT Want = (int)(Slice * Levels + Mip) == Changed ? 250 : Code(Mip, Slice);

        if (Got[t] != Want)
            T.Fail("mip %u slice %u texel (%u,%u) is %u, expected %u", Mip, Slice, x % Edge, y % Edge, Got[t], Want);
    }
    T.Ctx->PSSetShaderResources(0, 1, &None);
}

/* Another device opens the texture, reads all levels and changes one. */
static void Shared(Test &T)
{
    enum { EDGE = 32, COUNT = 4 };
    typedef HRESULT (WINAPI *CREATE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                     ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    CREATE Create = (CREATE)(void *)GetProcAddress(GetModuleHandleA("d3d11.dll"), "D3D11CreateDevice");
    const D3D_FEATURE_LEVEL Same = T.Dev->GetFeatureLevel();
    ID3D11Device *First = T.Dev, *Second = NULL;
    ID3D11DeviceContext *FirstContext = T.Ctx, *SecondContext = NULL;
    IDXGIDevice *Dxgi = NULL;
    IDXGIAdapter *Adapter = NULL;

    if (!T.Check(T.Dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&Dxgi), "IDXGIDevice"))
        return;
    T.Own(Dxgi);
    if (!T.Check(Dxgi->GetAdapter(&Adapter), "GetAdapter"))
        return;
    T.Own(Adapter);
    if (!T.Check(Create(Adapter, D3D_DRIVER_TYPE_UNKNOWN, NULL, 0, &Same, 1, D3D11_SDK_VERSION, &Second, NULL, &SecondContext),
                 "D3D11CreateDevice (second)"))
        return;
    T.Own(Second);
    T.Own(SecondContext);
    for (UINT i = 0; i < 4 && !T.Bad(); ++i)
    {
        const bool Blocks = i % 2 != 0;
        const UINT Slices = i / 2 ? 3 : 1, Levels = i ? (UINT)COUNT : 1;
        const UINT Changed = Levels - 1;
        ID3D11Texture2D *Texture = T.Mips(Blocks ? DXGI_FORMAT_BC4_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM, EDGE, EDGE, Levels, Slices,
                                          D3D11_BIND_SHADER_RESOURCE | (Blocks ? 0 : D3D11_BIND_RENDER_TARGET),
                                          D3D11_RESOURCE_MISC_SHARED, Solid(T, Blocks, EDGE, Levels, Slices));
        ID3D11Texture2D *Opened = NULL;
        IDXGIResource *Resource = NULL;
        HANDLE Handle = NULL;

        if (T.Bad() || !T.Check(Texture->QueryInterface(__uuidof(IDXGIResource), (void **)&Resource), "IDXGIResource"))
            break;
        T.Own(Resource);
        T.Check(Resource->GetSharedHandle(&Handle), "GetSharedHandle");
        T.WaitIdle();
        if (T.Bad() || !T.Check(Second->OpenSharedResource(Handle, __uuidof(ID3D11Texture2D), (void **)&Opened),
                                "OpenSharedResource"))
        {
            Blame(T, Blocks ? "BC4" : "R8G8B8A8", Slices > 1 ? "array" : "single image");
            break;
        }
        T.Own(Opened);
        /* The helpers work on the second device until its reads and its write are done. */
        T.Dev = Second;
        T.Ctx = SecondContext;
        ExpectSolid(T, Opened, EDGE, Levels, Slices, -1);
        if (!T.Bad())
        {
            BYTE Data[EDGE * EDGE * 4] = {};

            /* The first two bytes of a block are the ends; zeros behind them select the first. */
            for (UINT b = 0; b < sizeof(Data); ++b)
                Data[b] = !Blocks || b % 8 < 2 ? 250 : 0;
            SecondContext->UpdateSubresource(Opened, Changed, NULL, Data, EDGE * 4, 0);
        }
        T.WaitIdle();
        SecondContext->ClearState();
        T.Dev = First;
        T.Ctx = FirstContext;
        ExpectSolid(T, Texture, EDGE, Levels, Slices, (int)Changed);
        Blame(T, Blocks ? "BC4" : "R8G8B8A8", Slices > 1 ? "array" : "single image");
    }
}

/* Three floats per texel do not fill a power of two, which gives these levels their own pitch rule. */
static void Rgb32(Test &T)
{
    D3D11_SUBRESOURCE_DATA Data[LEVELS * SLICES] = {};
    static const UINT Patch[3] = {7, 8, 9};
    static const D3D11_BOX Box = {3, 2, 0, 4, 3, 1};

    for (UINT n = 0; n < ARRAYSIZE(Data); ++n)
    {
        const UINT Mip = n % LEVELS, Width = Level(EDGE_X, Mip), Height = Level(EDGE_Y, Mip);
        UINT *Words = (UINT *)T.Memory(Width * Height * 12);

        for (UINT t = 0; t < Width * Height; ++t)
        {
            Words[t * 3] = t % Width + 1;
            Words[t * 3 + 1] = t / Width + 1;
            Words[t * 3 + 2] = n + 1;
        }
        Data[n].pSysMem = Words;
        Data[n].SysMemPitch = Width * 12;
    }
    ID3D11Texture2D *Texture = T.Mips(DXGI_FORMAT_R32G32B32_UINT, EDGE_X, EDGE_Y, LEVELS, SLICES, D3D11_BIND_SHADER_RESOURCE,
                                      0, Data);
    ID3D11Texture2D *Copy = T.Mips(DXGI_FORMAT_R32G32B32_UINT, EDGE_X, EDGE_Y, LEVELS, SLICES, D3D11_BIND_SHADER_RESOURCE);
    if (T.Bad())
        return;
    T.Ctx->CopyResource(Copy, Texture);
    /* One texel of level 1 in the last slice. */
    T.Ctx->UpdateSubresource(Copy, (SLICES - 1) * LEVELS + 1, &Box, Patch, 12, 0);
    for (UINT Pass = 0; Pass < 2 && !T.Bad(); ++Pass)
    {
        ID3D11Texture2D *Source = Pass ? Copy : Texture;
        ID3D11Texture2D *Result = Target(T, DXGI_FORMAT_R32G32B32A32_UINT, EDGE_X, EDGE_Y * SLICES);
        ID3D11ShaderResourceView *View = T.Srv(Source);

        Cover(T);
        T.Ps("Texture2DArray<uint4> t : register(t0); cbuffer C : register(b0) { uint4 v; };\n"
             "uint4 main(float4 p : SV_Position) : SV_Target { return t.Load(uint4(p.x, (uint)p.y % 24, (uint)p.y / 24, v.x)); }\n");
        if (!T.Bad())
            T.Ctx->PSSetShaderResources(0, 1, &View);
        for (UINT n = 0; n < LEVELS * SLICES && !T.Bad(); ++n)
        {
            const UINT Mip = n % LEVELS, Slice = n / LEVELS, Width = Level(EDGE_X, Mip), Height = Level(EDGE_Y, Mip);

            Set(T, Mip, 0, 0, 0);
            T.Draw(3);
            const UINT *Shader = (const UINT *)T.ReadTexels(Result, 0, EDGE_X, EDGE_Y * SLICES, 1, 16);
            const UINT *Staging = (const UINT *)T.ReadTexels(Source, n, Width, Height, 1, 12);
            for (UINT t = 0; t < Width * Height && !T.Bad(); ++t)
            {
                const UINT x = t % Width, y = t / Width;
                const bool Patched = Pass && n == (SLICES - 1) * LEVELS + 1 && x == Box.left && y == Box.top;
                const UINT Plain[3] = {x + 1, y + 1, n + 1}, *Want = Patched ? Patch : Plain;
                const UINT *Got = Shader + ((Slice * EDGE_Y + y) * EDGE_X + x) * 4;

                for (UINT Way = 0; Way < 2; ++Way, Got = Staging + t * 3)
                    if (memcmp(Got, Want, 12))
                        T.Fail("%s of the %s: mip %u slice %u texel (%u,%u) is %u %u %u, expected %u %u %u",
                               Way ? "readback" : "Load", Pass ? "copy" : "upload", Mip, Slice, x, y, Got[0], Got[1], Got[2],
                               Want[0], Want[1], Want[2]);
            }
        }
    }
}

/* A video player or a streaming engine fills a new image for every draw, without a wait. */
static void DynamicBlocks(Test &T)
{
    enum { ROUNDS = 6 };

    for (UINT i = 0; i < 2 && !T.Bad(); ++i)
    {
        const DXGI_FORMAT Format = i ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC4_UNORM;
        const UINT Bytes = i ? 16 : 8;
        const D3D11_TEXTURE2D_DESC Desc = {EDGE_X, EDGE_Y, 1, 1, Format, {1, 0}, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE,
                                           D3D11_CPU_ACCESS_WRITE, 0};
        ID3D11Texture2D *Texture = NULL, *Result = Target(T, DXGI_FORMAT_R32_UINT, EDGE_X * ROUNDS, EDGE_Y);

        if (T.Bad() || !T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Texture), "CreateTexture2D (dynamic)"))
            break;
        T.Own(Texture);
        ID3D11ShaderResourceView *View = T.Srv(Texture);
        Cover(T);
        T.Ps(i ? "Texture2D t : register(t0);\nuint main(float4 p : SV_Position) : SV_Target {\n"
                 "  return (uint)(t.Load(int3((uint)p.x % 40, p.y, 0)).a * 255 + 0.5); }\n" :
                 "Texture2D t : register(t0);\nuint main(float4 p : SV_Position) : SV_Target {\n"
                 "  return (uint)(t.Load(int3((uint)p.x % 40, p.y, 0)).r * 255 + 0.5); }\n");
        if (!T.Bad())
            T.Ctx->PSSetShaderResources(0, 1, &View);
        for (UINT Round = 0; Round < ROUNDS && !T.Bad(); ++Round)
        {
            D3D11_MAPPED_SUBRESOURCE Mapped = {};

            if (!T.Check(T.Ctx->Map(Texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &Mapped), "Map (discard)"))
                break;
            for (UINT y = 0; y < EDGE_Y / 4; ++y)
                for (UINT x = 0; x < EDGE_X / 4; ++x)
                {
                    BYTE *Block = (BYTE *)Mapped.pData + y * Mapped.RowPitch + x * Bytes;
                    memset(Block, 0, Bytes);
                    Block[0] = Block[1] = (BYTE)(x + y * 11 + Round * 41);
                }
            T.Ctx->Unmap(Texture, 0);
            T.Viewport((float)(EDGE_X * Round), 0, EDGE_X, EDGE_Y);
            T.Draw(3);
        }
        const UINT *Got = (const UINT *)T.ReadTexels(Result, 0, EDGE_X * ROUNDS, EDGE_Y, 1, 4);
        for (UINT t = 0; t < EDGE_X * ROUNDS * EDGE_Y && !T.Bad(); ++t)
        {
            const UINT x = t % (EDGE_X * ROUNDS), y = t / (EDGE_X * ROUNDS), Round = x / EDGE_X;
            const UINT Want = (x % EDGE_X / 4 + y / 4 * 11 + Round * 41) & 255;

            if (Got[t] != Want)
                T.Fail("map %u texel (%u,%u) is %u, expected %u", Round, x % EDGE_X, y, Got[t], Want);
        }
        Blame(T, i ? "BC3" : "BC4", "dynamic");
    }
}

/* Load of every mip of a volume where the driver has no room for its tables of mips. */
static void VolumeGs(Test &T) { VolumeStages(T, VOLUMES_LOAD | VOLUMES_GS, 1, 0, 0, 0); }
static void VolumeGsSo(Test &T) { VolumeStages(T, VOLUMES_LOAD | VOLUMES_GS | VOLUMES_SO, 1, 0, 0, 0); }
static void VolumePrivate(Test &T) { VolumeStages(T, VOLUMES_LOAD, 1, 2, 0, 5); }
static void VolumeSamples(Test &T) { VolumeStages(T, VOLUMES_LOAD, 4, 0, 0, 0); }
static void VolumePlain(Test &T) { VolumeStages(T, VOLUMES_LOAD, 1, 0, 0, 0); }

const Case MipCases[] =
{
    {"mips_depth_array", 0, DepthArray, "all slices of depth arrays, both planes"},
    {"mips_depth_cube", 0, DepthCube, "the six faces of depth cubes"},
    {"mips_depth_level_views", 0, DepthMips<false>, "clears and draws to depth mips, one view per level"},
    {"mips_depth_all_levels", GATE_DEPTH_MIPS, DepthMips<true>, "same, one view of all levels"},
    {"mips_depth_copy", 0, DepthCopy, "CopyResource and readback of all depth levels"},
    {"mips_depth_upload", 0, DepthUpload, "initial data and staging copies of depth and stencil"},
    {"mips_dynamic_bc", 0, DynamicBlocks, "a dynamic BC texture mapped before each draw"},
    {"mips_volume", 0, VolumePlain, "Load of the mips of volumes in VS and PS"},
    {"mips_volume_gs", GS, VolumeGs, "same with a GS, which samples volumes"},
    {"mips_volume_gs_so", SOGS, VolumeGsSo, "same with stream output"},
    {"mips_volume_private", GATE_SRV_EXT, VolumePrivate, "same in VS and PS, no slot left to share"},
    {"mips_volume_msaa", GATE_MSAA, VolumeSamples, "same in VS and PS with 4 samples"},
    {"mips_shared", 0, Shared, "textures with mips and slices opened on a second device"},
    {"mips_rgb32", GATE_TEXTURE_FORMATS, Rgb32, "R32G32B32 mips and slices: Load, copies, readback"},
    {"mips_resource_min_lod", GATE_MIN_LOD, ResourceMinLod, "SetResourceMinLOD on every kind of view"},
};
const UINT MipCaseCount = ARRAYSIZE(MipCases);
