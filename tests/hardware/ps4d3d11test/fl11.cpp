/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Requirements of feature level 11_0 outside of its new shader stages
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The mip cases give each 4x4 block of each mip and slice its own color. A wrong color
 * therefore names the mip and the slice that the GPU has read instead.
 */
#include "test.h"
#include <math.h>

enum { FL11 = GATE_FL11 };

static const char FullVs[] =
    "float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n";

static bool Near(UINT a, UINT b, UINT Tolerance)
{
    for (UINT Shift = 0; Shift < 32; Shift += 8)
        if (abs((int)(a >> Shift & 255) - (int)(b >> Shift & 255)) > (int)Tolerance)
            return false;
    return true;
}

/* -------------------------------------------------------------- formats -- */

static UINT ToHalf(float Value)
{
    UINT Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    /* Positive and in the normal range, or zero: the tests need no more. */
    return Value < 1.0f / 16384 ? 0 : (((Bits >> 23) - 112) << 10) + ((Bits & 0x7fffff) >> 13) + (Bits >> 12 & 1);
}

static float FromHalf(UINT Half)
{
    const int Exponent = Half >> 10 & 31;
    const float Value = Exponent ? ldexpf((float)(1024 + (Half & 1023)), Exponent - 25) : ldexpf((float)(Half & 1023), -24);

    return Half & 0x8000 ? -Value : Value;
}

static UINT Unorm(float Value)
{
    return Value <= 0 ? 0 : Value >= 1 ? 255 : (UINT)(Value * 255 + 0.5f);
}

enum Encoding
{
    RGBA8, R8, R11G11B10F, RGBA16F, RGBA32F, BC1, BC2, BC3, BC4, BC5, BC6H, BC7, ENCODINGS
};

static const struct
{
    DXGI_FORMAT Format;
    UINT Bytes;             /* of a texel, or of a block */
    bool Blocks;
    UINT Tolerance;
} Formats[ENCODINGS] =
{
    {DXGI_FORMAT_R8G8B8A8_UNORM, 4, false, 1},
    {DXGI_FORMAT_R8_UNORM, 1, false, 1},
    {DXGI_FORMAT_R11G11B10_FLOAT, 4, false, 3},
    {DXGI_FORMAT_R16G16B16A16_FLOAT, 8, false, 1},
    {DXGI_FORMAT_R32G32B32A32_FLOAT, 16, false, 1},
    {DXGI_FORMAT_BC1_UNORM, 8, true, 2},
    {DXGI_FORMAT_BC2_UNORM, 16, true, 2},
    {DXGI_FORMAT_BC3_UNORM, 16, true, 2},
    {DXGI_FORMAT_BC4_UNORM, 8, true, 1},
    {DXGI_FORMAT_BC5_UNORM, 16, true, 1},
    {DXGI_FORMAT_BC6H_UF16, 16, true, 1},
    {DXGI_FORMAT_BC7_UNORM, 16, true, 1},
};

static void PutBits(BYTE *Block, UINT *Position, UINT Value, UINT Count)
{
    for (UINT i = 0; i < Count; ++i, ++*Position)
        Block[*Position / 8] |= (Value >> i & 1) << *Position % 8;
}

/* Half float that BC6H mode 11 makes of a 10-bit endpoint. */
static UINT Bc6Half(UINT Endpoint)
{
    const UINT Wide = Endpoint == 0 ? 0 : Endpoint == 1023 ? 0xffff : ((Endpoint << 16) + 0x8000) >> 10;

    return Wide * 31 >> 6;
}

static UINT Bc6Endpoint(UINT Value)
{
    UINT Best = 0;

    for (UINT i = 1; i < 1024; ++i)
        if (fabsf(FromHalf(Bc6Half(i)) - Value / 255.0f) < fabsf(FromHalf(Bc6Half(Best)) - Value / 255.0f))
            Best = i;
    return Best;
}

/* The color of block Cell (row * 4 + column) of a mip and slice, as a shader sees it. */
static UINT CellColor(Encoding Kind, UINT Mip, UINT Slice, UINT Cell)
{
    const UINT r = (Mip + 1) * 40, g = (Slice + 1) * 16, b = Cell * 16, a = 255 - Mip * 17;

    switch (Kind)
    {
        case RGBA8: case RGBA16F: case RGBA32F:
            return PIXEL(r, g, b, a);
        case R8: case BC4:
            return PIXEL(Mip * 48 + Slice * 4 + Cell / 4, 0, 0, 255);
        case BC5:
            return PIXEL(r, Slice * 16 + Cell, 0, 255);
        case BC2: case BC3:
            return PIXEL((r * 31 + 127) / 255 * 255 / 31, (g * 63 + 127) / 255 * 255 / 63,
                         (b * 31 + 127) / 255 * 255 / 31, a);
        case BC1:
            return PIXEL((r * 31 + 127) / 255 * 255 / 31, (g * 63 + 127) / 255 * 255 / 63,
                         (b * 31 + 127) / 255 * 255 / 31, 255);
        case BC7:
            return PIXEL(r | 1, g | 1, b | 1, a | 1);
        case BC6H:
            return PIXEL(Unorm(FromHalf(Bc6Half(Bc6Endpoint(r)))), Unorm(FromHalf(Bc6Half(Bc6Endpoint(g)))),
                         Unorm(FromHalf(Bc6Half(Bc6Endpoint(b)))), 255);
        default:
            return PIXEL(r, g, b, 255);
    }
}

/* One texel or block of that color. */
static void Encode(Encoding Kind, UINT Color, BYTE *Out)
{
    const UINT r = Color & 255, g = Color >> 8 & 255, b = Color >> 16 & 255, a = Color >> 24;
    const float f[4] = {r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
    UINT Position = 0;
    BYTE *Block = Out;

    memset(Out, 0, Formats[Kind].Bytes);
    switch (Kind)
    {
        case RGBA8:
            memcpy(Out, &Color, 4);
            break;
        case R8:
            Out[0] = (BYTE)r;
            break;
        case R11G11B10F:
            PutBits(Out, &Position, (ToHalf(f[0]) + 8) >> 4, 11);
            PutBits(Out, &Position, (ToHalf(f[1]) + 8) >> 4, 11);
            PutBits(Out, &Position, (ToHalf(f[2]) + 16) >> 5, 10);
            break;
        case RGBA16F:
            for (UINT i = 0; i < 4; ++i)
                PutBits(Out, &Position, ToHalf(f[i]), 16);
            break;
        case RGBA32F:
            memcpy(Out, f, 16);
            break;
        case BC2:
            memset(Out, a / 17 * 17, 8);
            Block += 8;
            /* fall through */
        case BC3:
            if (Kind == BC3)
            {
                Out[0] = Out[1] = (BYTE)a;
                Block += 8;
            }
            /* fall through */
        case BC1:
            for (UINT i = 0; i < 2; ++i)
            {
                PutBits(Block, &Position, (b * 31 + 127) / 255, 5);
                PutBits(Block, &Position, (g * 63 + 127) / 255, 6);
                PutBits(Block, &Position, (r * 31 + 127) / 255, 5);
            }
            break;
        case BC5:
            Out[8] = Out[9] = (BYTE)g;
            /* fall through */
        case BC4:
            Out[0] = Out[1] = (BYTE)r;
            break;
        case BC6H:
            PutBits(Out, &Position, 3, 5);
            for (UINT i = 0; i < 6; ++i)
                PutBits(Out, &Position, Bc6Endpoint(Color >> i % 3 * 8 & 255), 10);
            break;
        case BC7:
            PutBits(Out, &Position, 64, 7);
            for (UINT i = 0; i < 8; ++i)
                PutBits(Out, &Position, (Color >> i / 2 * 8 & 255) >> 1, 7);
            PutBits(Out, &Position, 3, 2);
            break;
        default:
            break;
    }
}

/* -------------------------------------------------------- mips and views -- */

enum Shape { IMAGE, ARRAY, CUBE, CUBE_ARRAY, VOLUME };

enum { EDGE = 16, LEVELS = 5, DEPTH = 8 };

static UINT SliceCount(Shape S)
{
    return S == IMAGE ? 1 : S == CUBE_ARRAY ? 12 : S == VOLUME ? (UINT)DEPTH : 6;
}

static UINT Larger(UINT a, UINT b) { return a > b ? a : b; }

/* The slice of a mip that belongs to slice Slice of the first one. */
static UINT SliceOfMip(Shape S, UINT Mip, UINT Slice)
{
    return S == VOLUME ? Slice * Larger(DEPTH >> Mip, 1) / DEPTH : Slice;
}

/* A 16x16 texture with all mips and their CellColor. */
static ID3D11Resource *MipTexture(Test &T, Encoding Kind, Shape S, UINT Bind, bool Empty = false, UINT Misc = 0)
{
    const UINT Slices = S == VOLUME ? 1 : SliceCount(S);
    D3D11_SUBRESOURCE_DATA *Data = (D3D11_SUBRESOURCE_DATA *)T.Memory(Slices * LEVELS * sizeof(*Data));

    for (UINT n = 0; n < Slices * LEVELS && !Empty; ++n)
    {
        const UINT Mip = n % LEVELS, Size = EDGE >> Mip, Grid = Larger(Size / 4, 1);
        const UINT Units = Formats[Kind].Blocks ? Grid : Size, Depth = S == VOLUME ? Larger(DEPTH >> Mip, 1) : 1;
        const UINT Bytes = Formats[Kind].Bytes;
        BYTE *Bits = (BYTE *)T.Memory(Units * Units * Depth * Bytes), *Out = Bits;

        for (UINT z = 0; z < Depth; ++z)
            for (UINT y = 0; y < Units; ++y)
                for (UINT x = 0; x < Units; ++x, Out += Bytes)
                    Encode(Kind, CellColor(Kind, Mip, S == VOLUME ? z : n / LEVELS,
                                           y * Grid / Units * 4 + x * Grid / Units), Out);
        Data[n].pSysMem = Bits;
        Data[n].SysMemPitch = Units * Bytes;
        Data[n].SysMemSlicePitch = Units * Units * Bytes;
    }
    if (S == VOLUME)
    {
        const D3D11_TEXTURE3D_DESC Desc = {EDGE, EDGE, DEPTH, LEVELS, Formats[Kind].Format, D3D11_USAGE_DEFAULT, Bind, 0, Misc};
        return T.Texture3d(Desc, Empty ? NULL : Data);
    }
    return T.Mips(Formats[Kind].Format, EDGE, EDGE, LEVELS, Slices, Bind,
                  Misc | (S == CUBE || S == CUBE_ARRAY ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0), Empty ? NULL : Data);
}

static ID3D11ShaderResourceView *MipSrv(Test &T, ID3D11Resource *Texture, Encoding Kind, Shape S, UINT First, UINT Count)
{
    static const D3D11_SRV_DIMENSION Dimensions[] =
    {
        D3D11_SRV_DIMENSION_TEXTURE2D, D3D11_SRV_DIMENSION_TEXTURE2DARRAY, D3D11_SRV_DIMENSION_TEXTURECUBE,
        D3D11_SRV_DIMENSION_TEXTURECUBEARRAY, D3D11_SRV_DIMENSION_TEXTURE3D
    };
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Formats[Kind].Format;
    Desc.ViewDimension = Dimensions[S];
    /* All views start with these two members. */
    Desc.Texture2D.MostDetailedMip = First;
    Desc.Texture2D.MipLevels = Count;
    if (S == ARRAY)
        Desc.Texture2DArray.ArraySize = SliceCount(S);
    else if (S == CUBE_ARRAY)
        Desc.TextureCubeArray.NumCubes = SliceCount(S) / 6;
    return T.Srv(Texture, &Desc);
}

/* Target 0 gets SampleLevel and target 1 Load: 4 x 4 points for each mip (across) and
 * slice (down). ONE is the mip that a view of one mip shows. */
static const char MipPs[] =
    "#if SHAPE == 0\nTexture2D T : register(t0);\n#define UVW float2(u, v)\n#define TEXEL int3(p, m)\n"
    "#elif SHAPE == 1\nTexture2DArray T : register(t0);\n#define UVW float3(u, v, s)\n#define TEXEL int4(p, s, m)\n"
    "#elif SHAPE == 2\nTextureCube T : register(t0);\n#define UVW Direction(s, u * 2 - 1, v * 2 - 1)\n"
    "#elif SHAPE == 3\nTextureCubeArray T : register(t0);\n#define UVW float4(Direction(s % 6, u * 2 - 1, v * 2 - 1), s / 6)\n"
    "#else\nTexture3D T : register(t0);\n#define UVW float3(u, v, (s + 0.5) / 8)\n#define TEXEL int4(p, s * max(8 >> l, 1) / 8, m)\n"
    "#endif\n"
    "SamplerState S : register(s0);\n"
    "float3 Direction(uint f, float s, float t) {\n"
    "  return f == 0 ? float3(1, -t, -s) : f == 1 ? float3(-1, -t, s) : f == 2 ? float3(s, 1, t) :\n"
    "         f == 3 ? float3(s, -1, -t) : f == 4 ? float3(s, -t, 1) : float3(-s, -t, -1); }\n"
    "struct Result { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
    "Result main(float4 position : SV_Position) {\n"
    "  uint2 q = (uint2)position.xy; uint l = q.x / 4, s = q.y / 4, m = l;\n"
    "  float u = ((q.x & 3) + 0.5) / 4, v = ((q.y & 3) + 0.5) / 4;\n"
    "#ifdef ONE\n"
    "  if (l != ONE) discard;\n"
    "  m = 0;\n"
    "#endif\n"
    "  uint2 p = (uint2)(float2(u, v) * max(16 >> l, 1));\n"
    "  Result r; r.a = T.SampleLevel(S, UVW, m);\n"
    "#ifdef TEXEL\n  r.b = T.Load(TEXEL);\n#else\n  r.b = 0;\n#endif\n"
    "  return r; }\n";

static UINT CellAt(UINT Mip, UINT x, UINT y)
{
    const UINT Grid = Larger((EDGE >> Mip) / 4, 1);

    return y * Grid / 4 * 4 + x * Grid / 4;
}

/* Describe the wrong mips of one target in Text; true if there are any. */
static bool WrongMips(Encoding Kind, Shape S, Pixels Got, char *Text)
{
    const UINT Slices = SliceCount(S), Tolerance = Formats[Kind].Tolerance;
    UINT Wrong = 0, Mask = 0, Mip = 0, Slice = 0, Color = 0, Expected = 0;

    for (UINT y = 0; y < Got.Height; ++y)
        for (UINT x = 0; x < Got.Width; ++x)
        {
            const UINT m = x / 4, s = y / 4;
            const UINT Right = CellColor(Kind, m, SliceOfMip(S, m, s), CellAt(m, x % 4, y % 4));
            if (Near(Got.At(x, y), Right, Tolerance))
                continue;
            if (Wrong++ == 0)
            {
                Mip = m;
                Slice = s;
                Color = Got.At(x, y);
                Expected = Right;
            }
            Mask |= 1U << m;
        }
    Text[0] = 0;
    if (!Wrong)
        return false;
    Text += sprintf(Text, "%u of %u points wrong, in mips", Wrong, Got.Width * Got.Height);
    for (UINT m = 0; m < LEVELS; ++m)
        if (Mask & 1U << m)
            Text += sprintf(Text, " %u", m);
    Text += sprintf(Text, "; mip %u slice %u is %08x, expected %08x", Mip, Slice, Color, Expected);
    for (UINT n = 0; n < LEVELS * Slices * 16; ++n)
        if (Near(Color, CellColor(Kind, n / 16 % LEVELS, n / 16 / LEVELS, n % 16), Tolerance))
        {
            sprintf(Text, ", the color of mip %u slice %u", n / 16 % LEVELS, n / 16 / LEVELS);
            break;
        }
    return true;
}

/* Compare what the view shows, or one view for each mip, with CellColor. */
static void ExpectMips(Test &T, Encoding Kind, Shape S, ID3D11Resource *Texture, bool OneView)
{
    char ShapeText[2] = {(char)('0' + S), 0}, One[2] = "0", Sampled[320], Loaded[320];
    const D3D_SHADER_MACRO Macros[] =
    {
        {"SHAPE", ShapeText}, {OneView ? "ALL" : "ONE", One}, {NULL, NULL}
    };
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    ID3D11PixelShader *Shader;

    T.Targets(LEVELS * 4, SliceCount(S) * 4, 2);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->PSSetSamplers(0, 1, &Sampler);
    for (UINT m = 0; m < (OneView ? 1U : (UINT)LEVELS); ++m)
    {
        ID3D11ShaderResourceView *View = MipSrv(T, Texture, Kind, S, m, OneView ? (UINT)LEVELS : 1);
        One[0] = (char)('0' + m);
        ID3DBlob *Code = T.Compile("ps_5_0", MipPs, Macros);
        if (T.Bad() || !T.Check(T.Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                                "CreatePixelShader"))
            return;
        T.Own(Shader);
        T.Ctx->PSSetShader(Shader, NULL, 0);
        T.Ctx->PSSetShaderResources(0, 1, &View);
        T.Draw(3);
    }
    Pixels SampleTarget = T.ReadTexture(T.Target(0)), LoadTarget = T.ReadTexture(T.Target(1));
    if (T.Bad())
        return;
    const bool HasLoad = S != CUBE && S != CUBE_ARRAY;
    const bool SampleWrong = WrongMips(Kind, S, SampleTarget, Sampled);
    const bool LoadWrong = HasLoad && WrongMips(Kind, S, LoadTarget, Loaded);
    if (SampleWrong && LoadWrong && !strcmp(Sampled, Loaded))
        T.Fail("SampleLevel and Load: %s", Sampled);
    else if (SampleWrong || LoadWrong)
        T.Fail("SampleLevel: %s%s%s", SampleWrong ? Sampled : "right", HasLoad ? ". Load: " : "",
               !HasLoad ? "" : LoadWrong ? Loaded : "right");
}

template <Shape S, Encoding KIND> static void Mips(Test &T)
{
    ExpectMips(T, KIND, S, MipTexture(T, KIND, S, D3D11_BIND_SHADER_RESOURCE), true);
}

/* Render CellColor into every mip and slice. */
static ID3D11Resource *RenderedMips(Test &T, Encoding Kind, Shape S, UINT Misc = 0)
{
    ID3D11Resource *Texture = MipTexture(T, Kind, S, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, true, Misc);
    ID3D11Buffer *Constant;
    UINT Values[4] = {};

    T.W = T.H = EDGE;
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("cbuffer C : register(b0) { uint mip, slice, grid, size; };\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  uint2 c = (uint2)p.xy * grid / size;\n"
         "  return float4((mip + 1) * 40, (slice + 1) * 16, (c.y * 4 + c.x) * 16, 255 - mip * 17) / 255.0; }\n", "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
    if (T.Bad())
        return NULL;
    T.Ctx->PSSetConstantBuffers(0, 1, &Constant);
    for (UINT m = 0; m < LEVELS; ++m)
        for (UINT s = 0; s < (S == VOLUME ? Larger(DEPTH >> m, 1) : SliceCount(S)); ++s)
        {
            D3D11_RENDER_TARGET_VIEW_DESC Desc = {};
            ID3D11RenderTargetView *View;
            const UINT Size = EDGE >> m;

            Desc.Format = Formats[Kind].Format;
            if (S == VOLUME)
            {
                Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
                Desc.Texture3D.MipSlice = m;
                Desc.Texture3D.FirstWSlice = s;
                Desc.Texture3D.WSize = 1;
            }
            else
            {
                Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                Desc.Texture2DArray.MipSlice = m;
                Desc.Texture2DArray.FirstArraySlice = s;
                Desc.Texture2DArray.ArraySize = 1;
            }
            if (!T.Check(T.Dev->CreateRenderTargetView(Texture, &Desc, &View), "CreateRenderTargetView (mip)"))
                return NULL;
            T.Own(View);
            Values[0] = m;
            Values[1] = s;
            Values[2] = Larger(Size / 4, 1);
            Values[3] = Size;
            T.Ctx->UpdateSubresource(Constant, 0, NULL, Values, 0, 0);
            T.Ctx->OMSetRenderTargets(1, &View, NULL);
            T.Viewport(0, 0, (float)Size, (float)Size);
            T.Draw(3);
        }
    T.Ctx->OMSetRenderTargets(0, NULL, NULL);
    return Texture;
}

template <Shape S, Encoding KIND, bool ONE_VIEW> static void RenderTargetMips(Test &T)
{
    ID3D11Resource *Texture = RenderedMips(T, KIND, S);

    if (!T.Bad())
        ExpectMips(T, KIND, S, Texture, ONE_VIEW);
}

/* Each mip is made from the one before it, through a view of that single mip. */
static void MipChain(Test &T)
{
    enum { WIDTH = 64, STEPS = 7 };
    ID3D11Texture2D *Texture = T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, WIDTH, WIDTH, STEPS, 1,
                                      D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR);

    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Ps("Texture2D T : register(t0); SamplerState S : register(s0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  float w, h; T.GetDimensions(w, h);\n"
         "  if (w == 1) return Color(64, 16, 0, 255);\n"
         "  return T.Sample(S, p.xy * 2 / w) + Color(0, 8, 0, 0); }\n", "ps_5_0");
    if (T.Bad())
        return;
    T.Ctx->PSSetSamplers(0, 1, &Sampler);
    for (UINT m = 0; m < STEPS; ++m)
    {
        D3D11_RENDER_TARGET_VIEW_DESC Desc = {};
        ID3D11RenderTargetView *View;
        ID3D11ShaderResourceView *None = NULL;
        static const float Clear[4] = {200 / 255.0f, 16 / 255.0f, 0, 1};

        Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        Desc.Texture2D.MipSlice = m;
        if (!T.Check(T.Dev->CreateRenderTargetView(Texture, &Desc, &View), "CreateRenderTargetView (mip)"))
            return;
        T.Own(View);
        T.Ctx->PSSetShaderResources(0, 1, &None);
        T.Ctx->OMSetRenderTargets(1, &View, NULL);
        if (m == 0)
        {
            T.Ctx->ClearRenderTargetView(View, Clear);
            continue;
        }
        ID3D11ShaderResourceView *Above = MipSrv(T, Texture, RGBA8, IMAGE, m - 1, 1);
        if (T.Bad())
            return;
        T.Ctx->PSSetShaderResources(0, 1, &Above);
        T.Viewport(0, 0, (float)(WIDTH >> m), (float)(WIDTH >> m));
        T.Draw(3);
    }
    T.Ctx->OMSetRenderTargets(0, NULL, NULL);
    for (UINT m = 0; m < STEPS && !T.Bad(); ++m)
    {
        const UINT Size = WIDTH >> m;
        const UINT *Got = (const UINT *)T.ReadTexels(Texture, m, Size, Size, 1, 4);
        for (UINT i = 0; Got && i < Size * Size && !T.Bad(); ++i)
            if (!Near(Got[i], PIXEL(200, 16 + 8 * m, 0, 255), 1))
                T.Fail("mip %u texel (%u,%u): got %08x, expected %08x", m, i % Size, i / Size, Got[i],
                       PIXEL(200, 16 + 8 * m, 0, 255));
    }
}

/* The mip that the hardware selects itself, with bias, gradients and clamps. */
static void MipSelection(Test &T)
{
    enum { WIDTH = 64, STEPS = 7 };
    static const char Source[] =
        "Texture2D T : register(t0); SamplerState S : register(s0); SamplerState Clamped : register(s1);\n"
        "float4 main(float4 p : SV_Position) : SV_Target {\n"
        "  uint2 q = (uint2)p.xy / 8; float s = 1 << q.x; float2 uv = p.xy * s / 64; float d = s / 64; float w, h, n;\n"
        "  if (q.y == 0) return T.Sample(S, uv);\n"
        "  if (q.y == 1) return T.SampleBias(S, uv, 1);\n"
        "  if (q.y == 2) return T.SampleGrad(S, uv, float2(d, 0), float2(0, d));\n"
        "  if (q.y == 3) return T.Sample(Clamped, uv);\n"
        "  if (q.y == 4) return Color((uint)(T.CalculateLevelOfDetail(S, uv) * 30 + 0.5), 0, 0, 255);\n"
        "  if (q.y == 5) return T.SampleLevel(S, uv, q.x + 0.5);\n"
        "  T.GetDimensions(q.x, w, h, n); return Color((uint)w, (uint)h, (uint)n, 255); }\n";
    D3D11_SUBRESOURCE_DATA Data[STEPS];
    D3D11_SAMPLER_DESC Desc = {};
    ID3D11SamplerState *Samplers[2] = {T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR), NULL};
    ID3D11ShaderResourceView *View;

    for (UINT m = 0; m < STEPS; ++m)
    {
        const UINT Size = WIDTH >> m;
        UINT *Texels = (UINT *)T.Memory(Size * Size * 4);
        for (UINT i = 0; i < Size * Size; ++i)
            Texels[i] = PIXEL(m * 30, 0, 0, 255);
        Data[m].pSysMem = Texels;
        Data[m].SysMemPitch = Size * 4;
        Data[m].SysMemSlicePitch = 0;
    }
    View = T.Srv(T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, WIDTH, WIDTH, STEPS, 1, D3D11_BIND_SHADER_RESOURCE, 0, Data));
    T.Targets(40, 56);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps(Source, "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    Samplers[0]->GetDesc(&Desc);
    Desc.MinLOD = 2;
    Desc.MaxLOD = 3;
    if (!T.Check(T.Dev->CreateSamplerState(&Desc, &Samplers[1]), "CreateSamplerState"))
        return;
    T.Own(Samplers[1]);
    T.Ctx->PSSetSamplers(0, 2, Samplers);
    T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);

    static const char *const Rows[] =
    {
        "Sample", "SampleBias", "SampleGrad", "Sample with MinLOD 2 and MaxLOD 3", "CalculateLevelOfDetail",
        "SampleLevel between two mips", "GetDimensions"
    };
    Pixels Got = T.ReadTexture(T.Target(0));
    if (T.Bad())
        return;
    for (UINT y = 0; y < 56; ++y)
        for (UINT x = 0; x < 40; ++x)
        {
            const UINT m = x / 8, Row = y / 8;
            const UINT Level[] = {m * 30, m * 30 + 30, m * 30, m < 2 ? 60U : m > 3 ? 90U : m * 30, m * 30, m * 30 + 15};
            const UINT Expected = Row < 6 ? PIXEL(Level[Row], 0, 0, 255) : PIXEL(WIDTH >> m, WIDTH >> m, STEPS, 255);
            if (!Near(Got.At(x, y), Expected, Row == 5 ? 2 : 1))
            {
                T.Fail("%s, mip %u: got %08x, expected %08x (red is the mip times 30)", Rows[Row], m, Got.At(x, y), Expected);
                return;
            }
        }
}

/* -------------------------------------------------------- GenerateMips -- */

/* Colors of the first mip: quarters of the image, halves of the depth. */
static UINT QuarterColor(UINT Slice, UINT x, UINT y, UINT z)
{
    return PIXEL(x < EDGE / 2 ? 40 : 200, y < EDGE / 2 ? 24 : 104, Slice * 16 + (z < DEPTH / 2 ? 8 : 40), 255);
}

/* Fill the first mip, let the driver make the others, and copy them out. */
static ID3D11Resource *GeneratedMips(Test &T, Encoding Kind, Shape S)
{
    ID3D11Resource *Texture = MipTexture(T, Kind, S, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, true,
                                         D3D11_RESOURCE_MISC_GENERATE_MIPS);
    const UINT Bytes = Formats[Kind].Bytes, Slices = S == VOLUME ? 1 : SliceCount(S), Depth = S == VOLUME ? (UINT)DEPTH : 1;
    BYTE *Texels = (BYTE *)T.Memory(EDGE * EDGE * Depth * Bytes);
    ID3D11ShaderResourceView *View = MipSrv(T, Texture, Kind, S, 0, LEVELS);

    for (UINT s = 0; s < Slices && !T.Bad(); ++s)
    {
        for (UINT i = 0; i < EDGE * EDGE * Depth; ++i)
            Encode(Kind, QuarterColor(s, i % EDGE, i / EDGE % EDGE, i / EDGE / EDGE), Texels + i * Bytes);
        T.Ctx->UpdateSubresource(Texture, s * LEVELS, NULL, Texels, EDGE * Bytes, EDGE * EDGE * Bytes);
    }
    if (!T.Bad())
        T.Ctx->GenerateMips(View);
    return Texture;
}

template <Shape S, Encoding KIND> static void GenerateMips(Test &T)
{
    ID3D11Resource *Texture = GeneratedMips(T, KIND, S);
    const UINT Slices = S == VOLUME ? 1 : SliceCount(S);

    for (UINT n = 0; n < Slices * LEVELS && !T.Bad(); ++n)
    {
        const UINT Mip = n % LEVELS, Size = EDGE >> Mip, Depth = S == VOLUME ? Larger(DEPTH >> Mip, 1) : 1;
        const BYTE *Got = (const BYTE *)T.ReadTexels(Texture, n, Size, Size, Depth, Formats[KIND].Bytes);

        for (UINT i = 0; Got && i < Size * Size * Depth; ++i)
        {
            const UINT x = i % Size, y = i / Size % Size, z = i / Size / Size;
            UINT Expected = 0, Color = 0;
            /* The average of the texels of the first mip that this one covers. */
            for (UINT c = 0; c < 4; ++c)
            {
                UINT Sum = 0;
                for (UINT k = 0; k < 8; ++k)
                    Sum += QuarterColor(n / LEVELS, (2 * x + (k & 1)) * EDGE / (2 * Size), (2 * y + (k >> 1 & 1)) * EDGE / (2 * Size),
                                        S == VOLUME ? (2 * z + (k >> 2)) * DEPTH / (2 * Depth) : 0) >> (8 * c) & 255;
                Expected |= (Sum + 4) / 8 << (8 * c);
                Color |= (KIND == RGBA8 ? Got[i * 4 + c] :
                          Unorm(FromHalf(((const USHORT *)Got)[i * 4 + c]))) << (8 * c);
            }
            if (!Near(Color, Expected, 3))
            {
                T.Fail("mip %u slice %u texel (%u,%u,%u): got %08x, expected %08x", Mip, n / LEVELS, x, y, z, Color, Expected);
                break;
            }
        }
    }
}

/* The same through a view of all mips. Points are the centers of the quarters. */
static void GeneratedMipsSampled(Test &T)
{
    ID3D11Resource *Texture = GeneratedMips(T, RGBA8, IMAGE);
    ID3D11ShaderResourceView *View = MipSrv(T, Texture, RGBA8, IMAGE, 0, LEVELS);
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);

    T.Targets(LEVELS * 2, 2);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("Texture2D T : register(t0); SamplerState S : register(s0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  uint2 q = (uint2)p.xy; return T.SampleLevel(S, float2(q.x & 1, q.y) * 0.5 + 0.25, q.x / 2) + float4(0, 0, q.x / 2 * 10 / 255.0, 0); }\n",
         "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->PSSetSamplers(0, 1, &Sampler);
    T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);
    Pixels Got = T.ReadTexture(T.Target(0));
    for (UINT i = 0; !T.Bad() && i < LEVELS * 4; ++i)
    {
        const UINT x = i % (LEVELS * 2), y = i / (LEVELS * 2), m = x / 2;
        const UINT Expected = m == LEVELS - 1 ? PIXEL(120, 64, 8 + 10 * m, 255) :
            QuarterColor(0, (x & 1) * 8, y * 8, 0) + (10 * m << 16);
        if (!Near(Got.At(x, y), Expected, 3))
            T.Fail("mip %u: got %08x, expected %08x (blue is 8 plus the mip times 10)", m, Got.At(x, y), Expected);
    }
}

/* --------------------------------------------------------- large objects -- */

/* Load and sample eight texels of a texture that is long in one direction. */
static void LongTexture(Test &T, UINT Width, UINT Height, UINT Slices)
{
    static const UINT Points[8] = {0, 1, 4095, 8191, 8192, 12288, 16382, 16383};
    static const UINT SlicePoints[8] = {0, 1, 511, 512, 1024, 1536, 2046, 2047};
    const UINT Texels = Width * Height;
    UINT *Data = (UINT *)T.Memory(Texels * Slices * 4);
    D3D11_SUBRESOURCE_DATA *Initial = (D3D11_SUBRESOURCE_DATA *)T.Memory(Slices * sizeof(*Initial));
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    char Expression[80], Dimensions[2][16];
    const D3D_SHADER_MACRO Macros[] =
    {
        {"TEXEL", Expression}, {"WIDTH", Dimensions[0]}, {"HEIGHT", Dimensions[1]}, {NULL, NULL}
    };
    UINT Values[8][4] = {};

    for (UINT s = 0; s < Slices; ++s)
    {
        for (UINT i = 0; i < Texels; ++i)
        {
            const UINT n = Slices > 1 ? s : Width > Height ? i % Width : i / Width;
            Data[s * Texels + i] = PIXEL(n & 255, n >> 8, Slices > 1 ? i : 7, 255);
        }
        Initial[s].pSysMem = Data + s * Texels;
        Initial[s].SysMemPitch = Width * 4;
    }
    ID3D11Texture2D *Texture = T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, Width, Height, 1, Slices, D3D11_BIND_SHADER_RESOURCE,
                                      0, Initial);
    ID3D11ShaderResourceView *View = T.Srv(Texture);
    for (UINT i = 0; i < 8; ++i)
        Values[i][0] = Slices > 1 ? SlicePoints[i] : Points[i];
    ID3D11Buffer *Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
    sprintf(Expression, "%s", Slices > 1 ? "int3(1, 1, n)" : Width > Height ? "int3(n, 1, 0)" : "int3(1, n, 0)");
    sprintf(Dimensions[0], "%u.0", Width);
    sprintf(Dimensions[1], "%u.0", Height);
    T.Targets(8, 2);
    T.Vs(T.Compile("vs_5_0", FullVs));
    ID3DBlob *Code = T.Compile("ps_5_0", Slices > 1 ?
        "Texture2DArray T : register(t0); SamplerState S : register(s0); cbuffer C : register(b0) { uint4 v[8]; };\n"
        "float4 main(float4 p : SV_Position) : SV_Target { uint n = v[(uint)p.x].x; int3 t = TEXEL;\n"
        "  return p.y < 1 ? T.Load(int4(t, 0)) : T.SampleLevel(S, float3((t.xy + 0.5) / float2(WIDTH, HEIGHT), t.z), 0); }\n" :
        "Texture2D T : register(t0); SamplerState S : register(s0); cbuffer C : register(b0) { uint4 v[8]; };\n"
        "float4 main(float4 p : SV_Position) : SV_Target { uint n = v[(uint)p.x].x; int3 t = TEXEL;\n"
        "  return p.y < 1 ? T.Load(t) : T.SampleLevel(S, (t.xy + 0.5) / float2(WIDTH, HEIGHT), 0); }\n", Macros);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11PixelShader *Shader;
    if (T.Bad() || !T.Check(T.Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                            "CreatePixelShader"))
        return;
    T.Own(Shader);
    T.Ctx->PSSetShader(Shader, NULL, 0);
    T.Ctx->PSSetConstantBuffers(0, 1, &Constant);
    T.Ctx->PSSetSamplers(0, 1, &Sampler);
    T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 16; ++i)
    {
        const UINT n = Values[i % 8][0];
        Expected.Data[i] = PIXEL(n & 255, n >> 8, Slices > 1 ? Width + 1 : 7, 255);
    }
    T.Expect(Expected);
}

static void Wide(Test &T) { LongTexture(T, 16384, 4, 1); }
static void Tall(Test &T) { LongTexture(T, 4, 16384, 1); }
static void ManySlices(Test &T) { LongTexture(T, 4, 4, 2048); }

/* Draw into a target of 16384 pixels, across the whole width. */
static void WideTarget(Test &T)
{
    enum { WIDTH = 16384, HEIGHT = 4 };
    ID3D11Texture2D *Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, WIDTH, HEIGHT, 1, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *View = T.Rtv(Texture);

    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("float4 main(float4 p : SV_Position) : SV_Target { uint x = (uint)p.x; return Color(x & 255, x >> 8, (uint)p.y, 255); }\n",
         "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &View, NULL);
    T.Viewport(0, 0, WIDTH, HEIGHT);
    T.Draw(3);
    const UINT *Got = (const UINT *)T.ReadTexels(Texture, 0, WIDTH, HEIGHT, 1, 4);
    for (UINT i = 0; Got && i < WIDTH * HEIGHT; ++i)
    {
        const UINT x = i % WIDTH, Expected = PIXEL(x & 255, x >> 8, i / WIDTH, 255);
        if (Got[i] != Expected)
        {
            T.Fail("pixel (%u,%u): got %08x, expected %08x", x, i / WIDTH, Got[i], Expected);
            return;
        }
    }
}

/* 16384 x 16384 texels in BC1, 128 MB; only the last block is written and read. */
static void Square(Test &T)
{
    enum { WIDTH = 16384 };
    static const D3D11_BOX Box = {WIDTH - 4, WIDTH - 4, 0, WIDTH, WIDTH, 1};
    ID3D11Texture2D *Texture = T.Mips(DXGI_FORMAT_BC1_UNORM, WIDTH, WIDTH, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    ID3D11ShaderResourceView *View = T.Srv(Texture);
    BYTE Block[8];

    T.Targets(2, 2);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("Texture2D T : register(t0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target { return T.Load(int3(16382 + (int2)p.xy, 0)); }\n", "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    Encode(BC1, PIXEL(255, 0, 255, 255), Block);
    T.Ctx->UpdateSubresource(Texture, 0, &Box, Block, 8, 8);
    T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);
    T.Expect(T.Image(PIXEL(255, 0, 255, 255)));
}

/* 15 mips of a 16384 x 1 image. */
static void WideMips(Test &T)
{
    enum { WIDTH = 16384, STEPS = 15 };
    D3D11_SUBRESOURCE_DATA Data[STEPS] = {};
    UINT *Texels = (UINT *)T.Memory(WIDTH * 2 * 4);

    for (UINT m = 0; m < STEPS; ++m)
    {
        const UINT Width = WIDTH >> m;
        Data[m].pSysMem = Texels;
        Data[m].SysMemPitch = Width * 4;
        for (UINT i = 0; i < Width; ++i)
            *Texels++ = PIXEL(m * 16, 100, 0, 255);
    }
    ID3D11ShaderResourceView *View = T.Srv(T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, WIDTH, 1, STEPS, 1,
                                                 D3D11_BIND_SHADER_RESOURCE, 0, Data));
    T.Targets(STEPS, 1);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("Texture2D T : register(t0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target { uint m = (uint)p.x; return T.Load(int3((16384u >> m) - 1, 0, m)); }\n",
         "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->PSSetShaderResources(0, 1, &View);
    T.Draw(3);
    Pixels Expected = T.Image();
    for (UINT m = 0; m < STEPS; ++m)
        Expected.At(m, 0) = PIXEL(m * 16, 100, 0, 255);
    T.Expect(Expected);
}

/* 160 MB; every feature level 11_0 device must allow at least 128 MB. */
static void LargeBuffer(Test &T)
{
    const UINT Bytes = 160U << 20, Words = Bytes / 4;
    static const UINT Last[4] = {0x11111111, 0x22222222, 0x33333333, PIXEL(1, 2, 3, 4)};
    static const UINT Offsets[2] = {0, 130U << 20};
    D3D11_BUFFER_DESC Desc = {Bytes, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
                              D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_SHADER_RESOURCE_VIEW_DESC View = {};
    ID3D11Buffer *Buffer;
    ID3D11ShaderResourceView *Srv;

    if (T.Bad() || !T.Check(T.Dev->CreateBuffer(&Desc, NULL, &Buffer), "CreateBuffer of 160 MB"))
        return;
    T.Own(Buffer);
    View.Format = DXGI_FORMAT_R32_TYPELESS;
    View.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    View.BufferEx.NumElements = Words;
    View.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    Srv = T.Srv(Buffer, &View);
    T.Targets(3, 1);
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Ps("ByteAddressBuffer B : register(t0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  uint x = (uint)p.x, v = B.Load(x == 0 ? 0 : x == 1 ? 130u << 20 : (160u << 20) - 4);\n"
         "  return Color(v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24); }\n", "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    for (UINT i = 0; i < 2; ++i)
    {
        const UINT Value = PIXEL(10 + i, 20, 30, 40);
        const D3D11_BOX Box = {Offsets[i], 0, 0, Offsets[i] + 4, 1, 1};
        T.Ctx->UpdateSubresource(Buffer, 0, &Box, &Value, 0, 0);
    }
    const D3D11_BOX End = {Bytes - 16, 0, 0, Bytes, 1, 1};
    T.Ctx->UpdateSubresource(Buffer, 0, &End, Last, 0, 0);
    T.Ctx->PSSetShaderResources(0, 1, &Srv);
    T.Draw(3);
    Pixels Expected = T.Image();
    Expected.At(0, 0) = PIXEL(10, 20, 30, 40);
    Expected.At(1, 0) = PIXEL(11, 20, 30, 40);
    Expected.At(2, 0) = Last[3];
    T.Expect(Expected);
}

/* -------------------------------------------------------- vertex inputs -- */

/* 32 elements feed 32 registers in reverse order, from one or from 32 buffers. Green in a
 * wrong pixel is the first wrong register plus 1. */
static void InputElements(Test &T, bool ManyBuffers)
{
    enum { ELEMENTS = 32, VERTICES = 3 };
    D3D11_INPUT_ELEMENT_DESC Elements[ELEMENTS];
    UINT Data[ELEMENTS][VERTICES * ELEMENTS] = {}, Strides[ELEMENTS], Offsets[ELEMENTS] = {};
    ID3D11Buffer *Buffers[ELEMENTS] = {};
    ID3DBlob *Code;

    for (UINT i = 0; i < ELEMENTS; ++i)
    {
        const D3D11_INPUT_ELEMENT_DESC Element =
            {"A", ELEMENTS - 1 - i, DXGI_FORMAT_R32_UINT, ManyBuffers ? i : 0, ManyBuffers ? 0 : i * 4,
             D3D11_INPUT_PER_VERTEX_DATA, 0};
        Elements[i] = Element;
        Strides[i] = ManyBuffers ? 4 + i % 4 * 4 : ELEMENTS * 4;
        for (UINT v = 0; v < VERTICES; ++v)
            Data[ManyBuffers ? i : 0][ManyBuffers ? v * Strides[i] / 4 : v * ELEMENTS + i] = (ELEMENTS - 1 - i) * 1000 + v;
    }
    T.Targets(8, 8);
    Code = T.Compile("vs_5_0",
        "struct VO { float4 p : SV_Position; nointerpolation float4 c : COLOR; };\n"
        "VO main(uint a[32] : A) {\n"
        "  VO o; uint v = a[0], bad = 0;\n"
        "  [unroll] for (int i = 31; i >= 0; --i) if (a[i] != (uint)i * 1000 + v) bad = i + 1;\n"
        "  o.p = float4(v == 2 ? 3 : -1, v == 1 ? 3 : -1, 0.5, 1); o.c = Color(v == 0 ? 90 : 0, bad, 0, 255); return o; }\n");
    T.Vs(Code);
    T.Ps("float4 main(float4 p : SV_Position, nointerpolation float4 c : COLOR) : SV_Target { return c; }\n");
    T.Layout(Elements, ELEMENTS, Code);
    for (UINT i = 0; i < (ManyBuffers ? (UINT)ELEMENTS : 1); ++i)
        Buffers[i] = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data[i], sizeof(Data[i]));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, ManyBuffers ? (UINT)ELEMENTS : 1, Buffers, Strides, Offsets);
    T.Draw(VERTICES);
    T.Expect(T.Image(PIXEL(90, 0, 0, 255)));
}

static void Elements32(Test &T) { InputElements(T, false); }
static void Buffers32(Test &T) { InputElements(T, true); }

/* ----------------------------------------------------- deferred contexts -- */

/* A command list with constants, a dynamic buffer and state runs twice, between draws of
 * the immediate context. */
static void DeferredDraws(Test &T)
{
    static const D3D11_INPUT_ELEMENT_DESC Element =
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    static const UINT Stride = 4, Offset = 0;
    D3D11_BUFFER_DESC Dynamic = {24, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11DeviceContext *Immediate = T.Ctx, *Deferred = NULL;
    ID3D11CommandList *List = NULL;
    ID3D11Buffer *Constant, *Vertices = NULL;
    UINT Values[4] = {};
    float Clear[4] = {0, 0, 1, 1};

    /* Four columns of 8 pixels and rows of 8; one square per draw. */
    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_5_0",
        "struct VO { float4 p : SV_Position; };\n"
        "VO main(uint id : ID) { VO o; uint n = id >> 3;\n"
        "  o.p = Corner(((n & 3) + (id & 1)) * 8, ((n >> 2) + (id >> 1 & 1)) * 8); return o; }\n");
    ID3D11VertexShader *Vs = T.Vs(Code);
    ID3D11PixelShader *Ps = T.Ps("cbuffer C : register(b0) { uint4 v; };\n"
                                 "float4 main() : SV_Target { return Color(v.x, v.y, 0, 255); }\n", "ps_5_0");
    ID3D11InputLayout *Layout = T.Layout(&Element, 1, Code);
    Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
    if (T.Bad() || !T.Check(T.Dev->CreateBuffer(&Dynamic, NULL, &Vertices), "CreateBuffer (dynamic)"))
        return;
    T.Own(Vertices);
    if (!T.Check(T.Dev->CreateDeferredContext(0, &Deferred), "CreateDeferredContext"))
        return;
    T.Own(Deferred);

    ID3D11RenderTargetView *Target = T.TargetView(0);
    T.Ctx = Deferred;
    Deferred->ClearRenderTargetView(Target, Clear);
    Deferred->OMSetRenderTargets(1, &Target, NULL);
    Deferred->VSSetShader(Vs, NULL, 0);
    Deferred->PSSetShader(Ps, NULL, 0);
    Deferred->PSSetConstantBuffers(0, 1, &Constant);
    Deferred->IASetInputLayout(Layout);
    Deferred->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
    Deferred->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Viewport(0, 0, 32, 32);
    for (UINT n = 0; n < 15 && !T.Bad(); ++n)
    {
        static const UINT Corners[6] = {0, 1, 2, 2, 1, 3};
        D3D11_MAPPED_SUBRESOURCE Mapped;
        if (!T.Check(Deferred->Map(Vertices, 0, D3D11_MAP_WRITE_DISCARD, 0, &Mapped), "Map (deferred context)"))
            break;
        for (UINT i = 0; i < 6; ++i)
            ((UINT *)Mapped.pData)[i] = n * 8 + Corners[i];
        Deferred->Unmap(Vertices, 0);
        Values[0] = 10 + n * 10;
        Values[1] = 200 - n;
        Deferred->UpdateSubresource(Constant, 0, NULL, Values, 0, 0);
        T.Draw(6);
    }
    T.Ctx = Immediate;
    if (T.Bad() || !T.Check(Deferred->FinishCommandList(FALSE, &List), "FinishCommandList"))
        return;
    T.Own(List);

    /* Nothing has run yet. */
    T.Expect(T.Image());
    if (T.Bad())
        return;
    Pixels Expected = T.Image(PIXEL(0, 0, 255, 255));
    for (UINT n = 0; n < 15; ++n)
        Expected.Rect(n % 4 * 8, n / 4 * 8, 8, 8, PIXEL(10 + n * 10, 200 - n, 0, 255));
    Immediate->ExecuteCommandList(List, TRUE);
    T.Expect(Expected);
    if (T.Bad())
        return;

    /* The state of the immediate context is still there. */
    T.Vs(T.Compile("vs_5_0", FullVs));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Immediate->ExecuteCommandList(List, TRUE);
    Values[0] = 1;
    Values[1] = 2;
    Immediate->UpdateSubresource(Constant, 0, NULL, Values, 0, 0);
    Immediate->PSSetConstantBuffers(0, 1, &Constant);
    T.Viewport(16, 24, 16, 8);
    T.Draw(3);
    Expected.Rect(16, 24, 16, 8, PIXEL(1, 2, 0, 255));
    T.Expect(Expected);

    /* Without TRUE the context has its default state afterwards. */
    if (T.Bad())
        return;
    Immediate->ExecuteCommandList(List, FALSE);
    ID3D11RenderTargetView *Bound = NULL;
    Immediate->OMGetRenderTargets(1, &Bound, NULL);
    if (Bound)
    {
        Bound->Release();
        T.Fail("ExecuteCommandList without restoring left a render target bound");
    }
}

/* Dispatches of a command list see the writes of each other and of the immediate context. */
static void DeferredDispatches(Test &T)
{
    enum { WORDS = 64 };
    ID3D11DeviceContext *Deferred = NULL;
    ID3D11CommandList *List = NULL;
    UINT Data[WORDS];

    for (UINT i = 0; i < WORDS; ++i)
        Data[i] = i;
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Data, sizeof(Data), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    ID3D11UnorderedAccessView *View = T.Uav(Buffer);
    ID3D11ComputeShader *Shader = T.Cs("RWStructuredBuffer<uint> B : register(u0);\n"
        "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) { B[i] = B[i] * 3 + 1; }\n");
    if (T.Bad() || !T.Check(T.Dev->CreateDeferredContext(0, &Deferred), "CreateDeferredContext"))
        return;
    T.Own(Deferred);
    Deferred->CSSetShader(Shader, NULL, 0);
    Deferred->CSSetUnorderedAccessViews(0, 1, &View, NULL);
    for (UINT i = 0; i < 3; ++i)
        Deferred->Dispatch(1, 1, 1);
    if (!T.Check(Deferred->FinishCommandList(FALSE, &List), "FinishCommandList"))
        return;
    T.Own(List);
    T.CsUav(0, View);
    T.Dispatch(1);
    T.Ctx->ExecuteCommandList(List, TRUE);
    T.Dispatch(1);
    for (UINT n = 0; n < 5; ++n)
        for (UINT i = 0; i < WORDS; ++i)
            Data[i] = Data[i] * 3 + 1;
    T.ExpectWords("buffer after five dispatches", Buffer, Data, WORDS);
}

/* ------------------------------------------------------------------ MSAA -- */

struct NamedFormat
{
    DXGI_FORMAT Format;
    const char *Name;
};

#define F(name) {DXGI_FORMAT_##name, #name}
/* Feature level 11_0 requires 4 samples for all of these, and 8 except for the first three. */
static const NamedFormat Multisampled[] =
{
    F(R32G32B32A32_FLOAT), F(R32G32B32A32_UINT), F(R32G32B32A32_SINT),
    F(R16G16B16A16_FLOAT), F(R16G16B16A16_UNORM), F(R16G16B16A16_UINT), F(R16G16B16A16_SNORM), F(R16G16B16A16_SINT),
    F(R32G32_FLOAT), F(R32G32_UINT), F(R32G32_SINT), F(R10G10B10A2_UNORM), F(R10G10B10A2_UINT), F(R11G11B10_FLOAT),
    F(R8G8B8A8_UNORM), F(R8G8B8A8_UNORM_SRGB), F(R8G8B8A8_UINT), F(R8G8B8A8_SNORM), F(R8G8B8A8_SINT),
    F(B8G8R8A8_UNORM), F(B8G8R8A8_UNORM_SRGB),
    F(R16G16_FLOAT), F(R16G16_UNORM), F(R16G16_UINT), F(R16G16_SNORM), F(R16G16_SINT),
    F(R32_FLOAT), F(R32_UINT), F(R32_SINT), F(R8G8_UNORM), F(R8G8_UINT), F(R8G8_SNORM), F(R8G8_SINT),
    F(R16_FLOAT), F(R16_UNORM), F(R16_UINT), F(R16_SNORM), F(R16_SINT),
    F(R8_UNORM), F(R8_UINT), F(R8_SNORM), F(R8_SINT), F(A8_UNORM),
    F(D16_UNORM), F(D24_UNORM_S8_UINT), F(D32_FLOAT), F(D32_FLOAT_S8X24_UINT),
};
#undef F

static UINT QualityLevels(Test &T, DXGI_FORMAT Format, UINT Samples)
{
    UINT Levels = 0;

    if (FAILED(T.Dev->CheckMultisampleQualityLevels(Format, Samples, &Levels)))
        return 0;
    return Levels;
}

template <UINT SAMPLES> static void MsaaSupport(Test &T)
{
    char Missing[520] = "";
    UINT Count = 0, Total = 0;

    for (UINT i = SAMPLES == 8 ? 3 : 0; i < ARRAYSIZE(Multisampled); ++i)
    {
        ++Total;
        if (QualityLevels(T, Multisampled[i].Format, SAMPLES))
            continue;
        ++Count;
        if (strlen(Missing) + strlen(Multisampled[i].Name) + 2 < sizeof(Missing) - 4)
            strcat(strcat(Missing, " "), Multisampled[i].Name);
        else if (strcmp(Missing + strlen(Missing) - 3, "..."))
            strcat(Missing, "...");
    }
    if (Count)
        T.Fail("%u of %u formats without %u samples:%s", Count, Total, SAMPLES, Missing);
}

/* Two draws with half of the samples each, resolved: the colors mix, sample by sample. */
template <UINT SAMPLES> static void MsaaResolve(Test &T)
{
    static const DXGI_FORMAT Kinds[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
    static const float Black[4] = {0, 0, 0, 1};
    const float *NoBlend = NULL;

    for (UINT n = 0; n < 2 && !T.Bad(); ++n)
    {
        const DXGI_FORMAT Format = Kinds[n];
        const UINT Samples = SAMPLES;
        D3D11_TEXTURE2D_DESC Desc = {64, 48, 1, 1, Format, {Samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11Texture2D *Texture = NULL, *Resolved;
        ID3D11RenderTargetView *View;

        if (!QualityLevels(T, Format, Samples))
        {
            T.Fail("no %u samples for %s", Samples, n ? "B8G8R8A8_UNORM" : "R8G8B8A8_UNORM");
            return;
        }
        T.Targets(64, 48);
        if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Texture), "CreateTexture2D (multisampled)"))
            return;
        T.Own(Texture);
        View = T.Rtv(Texture);
        Resolved = T.Texture(Format, 64, 48, 1, D3D11_BIND_RENDER_TARGET);
        T.Vs(T.Compile("vs_5_0", FullVs));
        T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11PixelShader *Red = T.Ps("float4 main() : SV_Target { return Color(240, 0, 0, 255); }\n");
        ID3D11PixelShader *Green = T.Ps("float4 main() : SV_Target { return Color(0, 160, 0, 255); }\n");
        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(View, Black);
        T.Ctx->OMSetRenderTargets(1, &View, NULL);
        T.Ctx->PSSetShader(Red, NULL, 0);
        T.Ctx->OMSetBlendState(NULL, NoBlend, 0x55);
        T.Viewport(0, 0, 40, 48);
        T.Draw(3);
        T.Ctx->PSSetShader(Green, NULL, 0);
        T.Ctx->OMSetBlendState(NULL, NoBlend, 0x88);
        T.Viewport(0, 0, 64, 32);
        T.Draw(3);
        T.Ctx->OMSetBlendState(NULL, NoBlend, ~0U);
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
        T.Ctx->ResolveSubresource(Resolved, 0, Texture, 0, Format);
        Pixels Got = T.ReadTexture(Resolved);
        for (UINT i = 0; !T.Bad() && i < 64 * 48; ++i)
        {
            const UINT x = i % 64, y = i / 64, r = x < 40 ? 120 : 0, g = y < 32 ? 40 : 0;
            const UINT Expected = n ? PIXEL(0, g, r, 255) : PIXEL(r, g, 0, 255);
            if (!Near(Got.At(x, y), Expected, 1))
                T.Fail("%s, %u samples, pixel (%u,%u): got %08x, expected %08x", n ? "BGRA8" : "RGBA8", Samples,
                       x, y, Got.At(x, y), Expected);
        }
    }
}

/* A near square, then a far one behind it. */
template <UINT SAMPLES> static void MsaaDepth(Test &T)
{
    static const NamedFormat Kinds[] =
    {
        {DXGI_FORMAT_D16_UNORM, "D16_UNORM"}, {DXGI_FORMAT_D32_FLOAT, "D32_FLOAT"},
        {DXGI_FORMAT_D32_FLOAT_S8X24_UINT, "D32_FLOAT_S8X24_UINT"}, {DXGI_FORMAT_D24_UNORM_S8_UINT, "D24_UNORM_S8_UINT"},
    };
    static const float Black[4] = {0, 0, 0, 1};

    for (UINT n = 0; n < ARRAYSIZE(Kinds) && !T.Bad(); ++n)
    {
        const NamedFormat &Kind = Kinds[n];
        const UINT Samples = SAMPLES;
        D3D11_TEXTURE2D_DESC Desc = {32, 32, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {Samples, 0}, D3D11_USAGE_DEFAULT,
                                     D3D11_BIND_RENDER_TARGET, 0, 0};
        ID3D11Texture2D *Color = NULL, *Depth = NULL;
        ID3D11RenderTargetView *View;
        ID3D11DepthStencilView *Dsv;

        if (!QualityLevels(T, Kind.Format, Samples) || !QualityLevels(T, Desc.Format, Samples))
        {
            T.Fail("no %u samples for %s", Samples, Kind.Name);
            return;
        }
        T.Targets(32, 32);
        if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Color), "CreateTexture2D (multisampled)"))
            return;
        T.Own(Color);
        Desc.Format = Kind.Format;
        Desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Depth), "CreateTexture2D (multisampled depth)"))
            return;
        T.Own(Depth);
        View = T.Rtv(Color);
        Dsv = T.Dsv(Depth);
        ID3D11VertexShader *Front = T.Vs("GO main(uint i : SV_VertexID) {\n"
            "  GO o; o.p = float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.25, 1); o.c = Color(200, 9, 9, 255); return o; }\n");
        ID3D11VertexShader *Behind = T.Vs("GO main(uint i : SV_VertexID) {\n"
            "  GO o; o.p = float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.75, 1); o.c = Color(9, 9, 200, 255); return o; }\n");
        T.Ps(PsColor);
        T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(View, Black);
        T.Ctx->ClearDepthStencilView(Dsv, D3D11_CLEAR_DEPTH, 0.5f, 0);
        T.Ctx->OMSetRenderTargets(1, &View, Dsv);
        T.Ctx->VSSetShader(Front, NULL, 0);
        T.Viewport(0, 0, 16, 32);
        T.Draw(3);
        T.Ctx->VSSetShader(Behind, NULL, 0);
        T.Viewport(0, 0, 32, 32);
        T.Draw(3);           /* Behind the clear value: invisible everywhere. */
        T.Ctx->ClearDepthStencilView(Dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        T.Viewport(0, 0, 32, 32);
        T.Draw(3);              /* The clear forgot the first draw. */
        T.Ctx->VSSetShader(Front, NULL, 0);
        T.Viewport(8, 8, 16, 16);
        T.Draw(3);
        T.Ctx->VSSetShader(Behind, NULL, 0);
        T.Viewport(0, 0, 32, 32);
        T.Draw(3);              /* Not nearer anywhere. */
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
        T.Ctx->ResolveSubresource(T.Target(0), 0, Color, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        Pixels Expected = T.Image(PIXEL(9, 9, 200, 255)), Got = T.ReadTexture(T.Target(0));
        Expected.Rect(8, 8, 16, 16, PIXEL(200, 9, 9, 255));
        for (UINT i = 0; !T.Bad() && i < 32 * 32; ++i)
            if (!Near(Got.Data[i], Expected.Data[i], 1))
                T.Fail("%s, %u samples, pixel (%u,%u): got %08x, expected %08x", Kind.Name, Samples, i % 32, i / 32,
                       Got.Data[i], Expected.Data[i]);
    }
}

/* --------------------------------------------------------------- queries -- */

static void Statistics(Test &T)
{
    D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};
    ID3D11Query *Query = T.Query(D3D11_QUERY_PIPELINE_STATISTICS);
    UINT Zeros[64] = {};

    T.Targets(32, 32);
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { i %= 3; return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n");
    T.Ps("float4 main() : SV_Target { return 1; }\n");
    T.Cs("RWStructuredBuffer<uint> B : register(u0);\n"
         "[numthreads(8, 4, 1)] void main(uint i : SV_GroupIndex) { B[i] = i; }\n");
    T.CsUav(0, T.Uav(T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Zeros, sizeof(Zeros), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4)));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Draw(6);          /* Outside of the query. */
    if (T.Bad())
        return;
    T.Ctx->Begin(Query);
    T.Draw(12);
    T.Dispatch(3, 2, 1);
    T.Draw(3);
    T.Ctx->End(Query);
    T.Draw(6);
    if (!T.Data(Query, &Data, sizeof(Data)))
        return;
    /* A device may share vertex results, clip into more triangles and count helper pixels. */
    if (Data.IAVertices != 15 || Data.IAPrimitives != 5 || !Data.VSInvocations || Data.VSInvocations > 15 ||
        Data.CInvocations != 5 || Data.CPrimitives < 5 || Data.PSInvocations < 5 * 32 * 32 ||
        Data.GSInvocations || Data.HSInvocations || Data.DSInvocations || Data.CSInvocations != 3 * 2 * 32)
        T.Fail("IA %u vertices (15) %u primitives (5), VS %u (1 to 15), GS %u (0), C %u (5) %u (5 or more), "
               "PS %u (5120 or more), HS %u (0), DS %u (0), CS %u (192)",
               (UINT)Data.IAVertices, (UINT)Data.IAPrimitives, (UINT)Data.VSInvocations, (UINT)Data.GSInvocations,
               (UINT)Data.CInvocations, (UINT)Data.CPrimitives, (UINT)Data.PSInvocations, (UINT)Data.HSInvocations,
               (UINT)Data.DSInvocations, (UINT)Data.CSInvocations);
}

/* A visible and an invisible draw decide about four others. */
static void Predicates(Test &T)
{
    ID3D11Predicate *Predicates[2] = {};
    const D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    Pixels Expected;

    T.Targets(32, 32);
    T.Vs(T.Compile("vs_5_0", FullVs));
    ID3D11PixelShader *Hidden = T.Ps("float4 main(float4 p : SV_Position) : SV_Target { if (p.x > 0) discard; return 1; }\n");
    ID3D11PixelShader *Shown = T.Ps("float4 main() : SV_Target { return Color(10, 20, 30, 255); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    for (UINT i = 0; i < 2; ++i)
    {
        if (!T.Check(T.Dev->CreatePredicate(&Desc, &Predicates[i]), "CreatePredicate"))
            return;
        T.Own(Predicates[i]);
        T.Ctx->PSSetShader(i ? Shown : Hidden, NULL, 0);
        T.Viewport(0, 0, 8, 8);
        T.Ctx->Begin(Predicates[i]);
        T.Draw(3);
        T.Ctx->End(Predicates[i]);
    }
    T.Ctx->PSSetShader(Shown, NULL, 0);
    for (UINT i = 0; i < 4; ++i)
    {
        /* Skipped when the result is the given value. */
        T.Ctx->SetPredication(Predicates[i >> 1], i & 1);
        T.Viewport((float)(i * 8), 16, 8, 8);
        T.Draw(3);
    }
    T.Ctx->SetPredication(NULL, FALSE);
    T.Viewport(0, 24, 8, 8);
    T.Draw(3);
    Expected = T.Image();
    Expected.Rect(0, 0, 8, 8, PIXEL(10, 20, 30, 255));
    Expected.Rect(8, 16, 16, 8, PIXEL(10, 20, 30, 255));
    Expected.Rect(0, 24, 8, 8, PIXEL(10, 20, 30, 255));
    T.Expect(Expected);
}

#define MIPS_OF(name, shape, text) \
    {"fl11_mips_" name "_rgba8", FL11, Mips<shape, RGBA8>, text ", R8G8B8A8_UNORM"}, \
    {"fl11_mips_" name "_r8", FL11, Mips<shape, R8>, text ", R8_UNORM"}, \
    {"fl11_mips_" name "_r11g11b10f", FL11, Mips<shape, R11G11B10F>, text ", R11G11B10_FLOAT"}, \
    {"fl11_mips_" name "_rgba16f", FL11, Mips<shape, RGBA16F>, text ", R16G16B16A16_FLOAT"}, \
    {"fl11_mips_" name "_rgba32f", FL11, Mips<shape, RGBA32F>, text ", R32G32B32A32_FLOAT"}, \
    {"fl11_mips_" name "_bc1", FL11, Mips<shape, BC1>, text ", BC1"}, \
    {"fl11_mips_" name "_bc2", FL11, Mips<shape, BC2>, text ", BC2"}, \
    {"fl11_mips_" name "_bc3", FL11, Mips<shape, BC3>, text ", BC3"}, \
    {"fl11_mips_" name "_bc4", FL11, Mips<shape, BC4>, text ", BC4"}, \
    {"fl11_mips_" name "_bc5", FL11, Mips<shape, BC5>, text ", BC5"}, \
    {"fl11_mips_" name "_bc6h", FL11, Mips<shape, BC6H>, text ", BC6H"}, \
    {"fl11_mips_" name "_bc7", FL11, Mips<shape, BC7>, text ", BC7"}

const Case FeatureLevelCases[] =
{
    MIPS_OF("2d", IMAGE, "SampleLevel and Load of all mips of a Texture2D"),
    MIPS_OF("array", ARRAY, "same, 6 slices"),
    MIPS_OF("cube", CUBE, "SampleLevel of all mips of a cube"),
    MIPS_OF("cube_array", CUBE_ARRAY, "same, two cubes"),
    MIPS_OF("3d", VOLUME, "SampleLevel and Load of all mips of a Texture3D"),
    {"fl11_mips_lod", FL11, MipSelection, "Sample, bias, gradients, clamps and CalculateLevelOfDetail select the mip"},
    {"fl11_rendered_mips_2d", FL11, RenderTargetMips<IMAGE, RGBA8, true>, "all mips through one view, after a draw into each"},
    {"fl11_rendered_mips_2d_rgba16f", FL11, RenderTargetMips<IMAGE, RGBA16F, true>, "same, R16G16B16A16_FLOAT"},
    {"fl11_rendered_mips_array", FL11, RenderTargetMips<ARRAY, RGBA8, true>, "same, 6 slices"},
    {"fl11_rendered_mips_cube", FL11, RenderTargetMips<CUBE, RGBA8, true>, "same, cube"},
    {"fl11_rendered_mips_3d", FL11, RenderTargetMips<VOLUME, RGBA8, true>, "same, Texture3D"},
    {"fl11_mip_views_2d", FL11, RenderTargetMips<IMAGE, RGBA8, false>, "same, through a view of each single mip"},
    {"fl11_mip_views_2d_rgba16f", FL11, RenderTargetMips<IMAGE, RGBA16F, false>, "same, R16G16B16A16_FLOAT"},
    {"fl11_mip_views_array", FL11, RenderTargetMips<ARRAY, RGBA8, false>, "same, 6 slices"},
    {"fl11_mip_views_cube", FL11, RenderTargetMips<CUBE, RGBA8, false>, "same, cube"},
    {"fl11_mip_chain", FL11, MipChain, "each mip is drawn from a view of the one above it"},
    {"fl11_generate_mips_2d", FL11, GenerateMips<IMAGE, RGBA8>, "GenerateMips, result copied out"},
    {"fl11_generate_mips_2d_rgba16f", FL11, GenerateMips<IMAGE, RGBA16F>, "same, R16G16B16A16_FLOAT"},
    {"fl11_generate_mips_array", FL11, GenerateMips<ARRAY, RGBA8>, "same, 6 slices"},
    {"fl11_generate_mips_cube", FL11, GenerateMips<CUBE, RGBA8>, "same, cube"},
    {"fl11_generate_mips_3d", FL11, GenerateMips<VOLUME, RGBA8>, "same, Texture3D"},
    {"fl11_generate_mips_sampled", FL11, GeneratedMipsSampled, "same, 2D, through a view of all mips"},
    {"fl11_texture_16k_wide", FL11, Wide, "texture of 16384 x 4 texels"},
    {"fl11_texture_16k_tall", FL11, Tall, "texture of 4 x 16384 texels"},
    {"fl11_texture_16k_target", FL11, WideTarget, "render target of 16384 x 4 pixels"},
    {"fl11_texture_16k_mips", FL11, WideMips, "15 mips of 16384 x 1 texels"},
    {"fl11_texture_2048_slices", FL11, ManySlices, "array of 2048 slices"},
    {"fl11_texture_16k_square", FL11, Square, "16384 x 16384 texels in BC1, 128 MB"},
    {"fl11_buffer_160mb", FL11, LargeBuffer, "raw buffer of 160 MB"},
    {"fl11_input_32_elements", FL11, Elements32, "32 input elements from one vertex buffer"},
    {"fl11_input_32_buffers", FL11, Buffers32, "32 input elements from 32 vertex buffers"},
    {"fl11_deferred_draws", FL11, DeferredDraws, "command list with draws, dynamic data and constants, executed three times"},
    {"fl11_deferred_dispatches", FL11 | GATE_COMPUTE, DeferredDispatches, "command list with dispatches"},
    {"fl11_msaa_4x_formats", FL11 | GATE_MSAA | GATE_MSAA_DEPTH | GATE_MSAA_FORMATS | GATE_MSAA_OPAQUE,
     MsaaSupport<4>, "4 samples reported for all required formats"},
    {"fl11_msaa_8x_formats", FL11 | GATE_MSAA | GATE_MSAA_DEPTH | GATE_MSAA_FORMATS | GATE_MSAA_OPAQUE,
     MsaaSupport<8>, "8 samples reported for all required formats"},
    {"fl11_msaa_4x_resolve", FL11 | GATE_MSAA, MsaaResolve<4>, "4 samples, sample mask, resolve"},
    {"fl11_msaa_8x_resolve", FL11 | GATE_MSAA, MsaaResolve<8>, "same, 8 samples"},
    {"fl11_msaa_4x_depth", FL11 | GATE_MSAA | GATE_MSAA_DEPTH, MsaaDepth<4>, "depth test with 4 samples, every depth format"},
    {"fl11_msaa_8x_depth", FL11 | GATE_MSAA | GATE_MSAA_DEPTH, MsaaDepth<8>, "same, 8 samples"},
    {"fl11_statistics", FL11 | GATE_STATISTICS | GATE_COMPUTE, Statistics, "pipeline statistics of draws and dispatches"},
    {"fl11_predicate", FL11 | GATE_PREDICATE, Predicates, "occlusion predicates decide about draws"},
    {"fl11_predicate_compute", FL11 | GATE_COMPUTE, PredicatedCompute, "same about dispatches, UAV clears and CopyStructureCount"},
    {"fl11_predicate_compute_gpu", FL11 | GATE_COMPUTE | GATE_PREDICATE | OPT_IN, PredicatedCompute, "same, the GPU decides about all of them"},
};
const UINT FeatureLevelCaseCount = ARRAYSIZE(FeatureLevelCases);
