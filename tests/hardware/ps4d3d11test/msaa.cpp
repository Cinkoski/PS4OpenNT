/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Formats with 4 and 8 samples: clear, draw, load, copy, resolve and depth
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "test.h"

/* Size of every multisampled image. The draws cover the left DRAWN columns. */
#define SIZE 16
#define DRAWN 12

struct ColorFormat
{
    DXGI_FORMAT Format;
    const char *Name;       /* The letters before the first '_' name the channels. */
};

#define F(name) {DXGI_FORMAT_##name, #name}
/* The formats that no GfxMsaaFormatsProbe needs. The first one has no 8 samples. */
static const ColorFormat BaseFormats[] =
{
    F(R32G32B32A32_FLOAT), F(R16G16B16A16_FLOAT), F(R16G16B16A16_UNORM), F(R32G32_FLOAT), F(R10G10B10A2_UNORM),
    F(R11G11B10_FLOAT), F(R8G8B8A8_UNORM), F(R8G8B8A8_UNORM_SRGB), F(R8G8B8A8_UINT), F(R8G8B8A8_SINT),
    F(B8G8R8A8_UNORM), F(R16G16_FLOAT), F(R16G16_UNORM), F(R32_FLOAT), F(R8G8_UNORM), F(R16_FLOAT), F(R16_UNORM),
    F(R8_UNORM),
};
/* The first two have no 8 samples. */
static const ColorFormat MoreFormats[] =
{
    F(R32G32B32A32_UINT), F(R32G32B32A32_SINT),
    F(R16G16B16A16_UINT), F(R16G16B16A16_SNORM), F(R16G16B16A16_SINT), F(R32G32_UINT), F(R32G32_SINT),
    F(R10G10B10A2_UINT), F(R8G8B8A8_SNORM), F(B8G8R8A8_UNORM_SRGB), F(R16G16_UINT), F(R16G16_SNORM),
    F(R16G16_SINT), F(R32_UINT), F(R32_SINT), F(R8G8_UINT), F(R8G8_SNORM), F(R8G8_SINT), F(R16_UINT),
    F(R16_SNORM), F(R16_SINT), F(R8_UINT), F(R8_SNORM), F(R8_SINT), F(A8_UNORM),
};
static const ColorFormat OpaqueFormats[] = {F(B5G6R5_UNORM), F(B8G8R8X8_UNORM), F(B8G8R8X8_UNORM_SRGB)};
#undef F

static const char TriangleVs[] =
    "float4 main(uint i : SV_VertexID) : SV_Position {\n"
    "  return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.25, 1); }\n";

/* Green for a texel with the right value; else the wrong channels in red, the sample in blue. */
static const char ReadPs[] =
    "Texture2DMS<TYPE> Samples : register(t0);\n"
    "Texture2D<float4> Resolved : register(t1);\n"
    "cbuffer C : register(b0) { float4 Cleared, Drawn, Slack; };\n"
    "float4 main(float4 p : SV_Position) : SV_Target {\n"
    "  int2 xy = (int2)p.xy % 16;\n"
    "  uint i = (uint)(xy.x + xy.y) % COUNT;\n"
    "  bool inside = xy.x < 12;\n"
    "#ifdef RESOLVED\n"
    "  float4 v = Resolved.Load(int3(xy, 0)), e = inside ? (Cleared + Drawn) / 2 : Cleared;\n"
    "#else\n"
    "  float4 v = (float4)Samples.Load(xy, i), e = inside && i % 2 == 0 ? Drawn : Cleared;\n"
    "#endif\n"
    "  bool4 bad = abs(v - e) > 0.01 + Slack;\n"
    "  uint mask = (bad.x ? 1 : 0) + (bad.y ? 2 : 0) + (bad.z ? 4 : 0) + (bad.w ? 8 : 0);\n"
    "  return mask ? Color(mask, 0, i, 255) : Color(0, 255, 0, 255); }\n";

static const char DepthPs[] =
    "Texture2DMS<float4> Z : register(t0);\n"
    "Texture2DMS<uint4> S : register(t1);\n"
    "float4 main(float4 p : SV_Position) : SV_Target {\n"
    "  int2 xy = (int2)p.xy % 16;\n"
    "  uint i = (uint)(xy.x + xy.y) % COUNT;\n"
    "  bool drawn = xy.x < 12 && i % 2 == 0;\n"
    "  uint mask = abs(Z.Load(xy, i).x - (drawn ? 0.25 : 0.75)) > 0.001 ? 1 : 0;\n"
    "#ifdef STENCIL\n"
    "  if (S.Load(xy, i).y != (drawn ? 0xa5 : 0x5a)) mask += 2;\n"
    "#endif\n"
    "  return mask ? Color(mask, 0, i, 255) : Color(0, 255, 0, 255); }\n";

enum Kind { KIND_FLOAT, KIND_SNORM, KIND_UINT, KIND_SINT, KIND_COUNT };

static UINT QualityLevels(Test &T, DXGI_FORMAT Format, UINT Samples)
{
    UINT Levels = 0;

    if (FAILED(T.Dev->CheckMultisampleQualityLevels(Format, Samples, &Levels)))
        return 0;
    return Levels;
}

static ID3D11Texture2D *Image(Test &T, DXGI_FORMAT Format, UINT Samples, UINT Bind)
{
    D3D11_TEXTURE2D_DESC Desc = {SIZE, SIZE, 1, 1, Format, {Samples, 0}, D3D11_USAGE_DEFAULT, Bind, 0, 0};
    ID3D11Texture2D *Texture = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Texture), "CreateTexture2D (multisampled)"))
        return NULL;
    T.Own(Texture);
    return Texture;
}

static ID3D11ShaderResourceView *SamplesView(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    return T.Srv(Texture, &Desc);
}

static ID3D11RenderTargetView *SamplesTarget(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format)
{
    D3D11_RENDER_TARGET_VIEW_DESC Desc = {};
    ID3D11RenderTargetView *View = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
    if (T.Bad() || !T.Check(T.Dev->CreateRenderTargetView(Texture, &Desc, &View), "CreateRenderTargetView"))
        return NULL;
    T.Own(View);
    return View;
}

static ID3D11PixelShader *Shader(Test &T, const char *Source, const char *Type, UINT Samples, const char *Option)
{
    const char *Count = Samples == 8 ? "8" : "4";
    const D3D_SHADER_MACRO Macros[] = {{"TYPE", Type}, {"COUNT", Count}, {Option, "1"}, {NULL, NULL}};
    ID3DBlob *Code = T.Compile("ps_4_1", Source, Macros);
    ID3D11PixelShader *Result = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Result),
                            "CreatePixelShader"))
        return NULL;
    T.Own(Result);
    return Result;
}

/* Write the value into every second sample of the left columns. */
static void DrawEvenSamples(Test &T, ID3D11RenderTargetView *View, ID3D11DepthStencilView *Dsv, ID3D11PixelShader *Ps)
{
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &View, Dsv);
    T.Ctx->PSSetShader(Ps, NULL, 0);
    T.Ctx->OMSetBlendState(NULL, NULL, 0x55);
    T.Viewport(0, 0, DRAWN, SIZE);
    T.Draw(3);
    T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
    T.Ctx->OMSetRenderTargets(0, NULL, NULL);
}

static void ReadTo(Test &T, UINT Tile, ID3D11PixelShader *Ps)
{
    ID3D11RenderTargetView *View = T.TargetView(0);

    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &View, NULL);
    T.Ctx->PSSetShader(Ps, NULL, 0);
    T.Viewport((float)(Tile * SIZE), 0, SIZE, SIZE);
    T.Draw(3);
}

/* Collects "NAME:tile(count of wrong pixels, color of the first)" of every tile that is not green. */
static void Judge(Test &T, const char *Name, const char *const *Tiles, UINT Count, char *Errors, size_t Size)
{
    Pixels Got = T.ReadTexture(T.Target(0));

    for (UINT Tile = 0; !T.Bad() && Tile < Count; ++Tile)
    {
        UINT Wrong = 0, First = 0;

        for (UINT i = 0; i < SIZE * SIZE; ++i)
        {
            const UINT Color = Got.At(Tile * SIZE + i % SIZE, i / SIZE);

            if (Color != PIXEL(0, 255, 0, 255) && !Wrong++)
                First = Color;
        }
        if (!Wrong)
            continue;
        const size_t Used = strlen(Errors);
        if (Used + strlen(Name) + 64 < Size)
            sprintf(Errors + Used, " %s:%s(%u px, first %08x)", Name, Tiles[Tile], Wrong, First);
        else if (Used + 4 < Size && strcmp(Errors + Used - 3, "..."))
            strcat(Errors, "...");
    }
}

static Kind KindOf(const char *Name)
{
    return strstr(Name, "_UINT") ? KIND_UINT : strstr(Name, "_SINT") ? KIND_SINT :
           strstr(Name, "_SNORM") ? KIND_SNORM : KIND_FLOAT;
}

/* Clear, draw into half of the samples, copy, load every sample of both images, resolve. */
static void ColorFormats(Test &T, const ColorFormat *Formats, UINT Count, UINT Samples)
{
    static const char *const Tiles[] = {"load", "copy", "resolve"};
    static const char *const Types[] = {"float4", "float4", "uint4", "int4"};
    static const char *const Outputs[] =
    {
        "float4 main() : SV_Target { return float4(1, 0.25, 0.5, 0); }\n",
        "float4 main() : SV_Target { return float4(-1, 0.25, -0.5, 0); }\n",
        "uint4 main() : SV_Target { return uint4(100, 2, 90, 2); }\n",
        "int4 main() : SV_Target { return int4(-100, 2, 90, -2); }\n",
    };
    static const float Cleared[KIND_COUNT][4] =
        {{0.25f, 0.5f, 0.75f, 1}, {0.25f, -0.5f, 0.75f, 1}, {3, 5, 7, 1}, {-3, 5, -7, 1}};
    static const float Drawn[KIND_COUNT][4] =
        {{1, 0.25f, 0.5f, 0}, {-1, 0.25f, -0.5f, 0}, {100, 2, 90, 2}, {-100, 2, 90, -2}};
    ID3D11PixelShader *Draw[KIND_COUNT + 1], *Read[KIND_COUNT], *Resolve;
    char Errors[480] = "";

    T.Targets(3 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (UINT k = 0; k < KIND_COUNT; ++k)
    {
        Draw[k] = Shader(T, Outputs[k], Types[k], Samples, "NONE");
        Read[k] = Shader(T, ReadPs, Types[k], Samples, "NONE");
    }
    /* Half of 1 is no value of a two-bit alpha channel. */
    Draw[KIND_COUNT] = Shader(T, "float4 main() : SV_Target { return float4(1, 0.25, 0.5, 1); }\n", "float4",
                              Samples, "NONE");
    Resolve = Shader(T, ReadPs, "float4", Samples, "RESOLVED");

    for (UINT n = 0; n < Count && !T.Bad(); ++n)
    {
        const ColorFormat &Format = Formats[n];
        const Kind Kind = KindOf(Format.Name);
        const bool Integer = Kind == KIND_UINT || Kind == KIND_SINT, Alpha2 = Format.Format == DXGI_FORMAT_R10G10B10A2_UNORM;
        const UINT Bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        float Values[3][4] = {};

        if (!QualityLevels(T, Format.Format, Samples))
        {
            if (strlen(Errors) + strlen(Format.Name) + 16 < sizeof(Errors))
                sprintf(Errors + strlen(Errors), " %s:unsupported", Format.Name);
            continue;
        }
        for (UINT c = 0; c < 4; ++c)
        {
            const char *Channel = strchr(Format.Name, "RGBA"[c]);
            const bool Present = Channel && Channel < strchr(Format.Name, '_');

            Values[0][c] = Present ? Cleared[Kind][c] : c == 3 ? 1.0f : 0.0f;
            Values[1][c] = Present ? (Alpha2 && c == 3 ? 1.0f : Drawn[Kind][c]) : Values[0][c];
            Values[2][c] = Format.Format == DXGI_FORMAT_B5G6R5_UNORM ? 0.03f : 0.0f;
        }

        ID3D11Texture2D *Source = Image(T, Format.Format, Samples, Bind);
        ID3D11Texture2D *Copy = Image(T, Format.Format, Samples, Bind);
        ID3D11RenderTargetView *View = SamplesTarget(T, Source, Format.Format);
        ID3D11ShaderResourceView *Views[] = {SamplesView(T, Source, Format.Format), SamplesView(T, Copy, Format.Format)};
        ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
        if (T.Bad())
            break;
        T.Ctx->ClearRenderTargetView(View, Cleared[Kind]);
        DrawEvenSamples(T, View, NULL, Draw[Alpha2 ? KIND_COUNT : (UINT)Kind]);
        T.Ctx->CopyResource(Copy, Source);
        T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
        for (UINT Tile = 0; Tile < 2; ++Tile)
        {
            T.Ctx->PSSetShaderResources(0, 1, &Views[Tile]);
            ReadTo(T, Tile, Read[Kind]);
        }
        if (!Integer)
        {
            ID3D11Texture2D *Single = T.Texture(Format.Format, SIZE, SIZE, 1, Bind);
            ID3D11ShaderResourceView *SingleView = T.Srv(Single);

            if (T.Bad())
                break;
            T.Ctx->ResolveSubresource(Single, 0, Source, 0, Format.Format);
            T.Ctx->PSSetShaderResources(1, 1, &SingleView);
            ReadTo(T, 2, Resolve);
        }
        Judge(T, Format.Name, Tiles, Integer ? 2 : 3, Errors, sizeof(Errors));
        if (T.Bad())
        {
            /* Name the format of a failed call. */
            char Message[200];
            _snprintf(Message, sizeof(Message) - 1, "%s", T.Message);
            Message[sizeof(Message) - 1] = 0;
            _snprintf(T.Message, sizeof(T.Message) - 1, "%s: %s", Format.Name, Message);
        }
    }
    if (Errors[0])
        T.Fail("%u samples:%s", Samples, Errors);
}

template <UINT SAMPLES> static void Base(Test &T)
{
    const UINT First = SAMPLES == 8 ? 1 : 0;
    ColorFormats(T, BaseFormats + First, ARRAYSIZE(BaseFormats) - First, SAMPLES);
}

template <UINT SAMPLES> static void More(Test &T)
{
    const UINT First = SAMPLES == 8 ? 2 : 0;
    ColorFormats(T, MoreFormats + First, ARRAYSIZE(MoreFormats) - First, SAMPLES);
}

template <UINT SAMPLES> static void Opaque(Test &T)
{
    ColorFormats(T, OpaqueFormats, ARRAYSIZE(OpaqueFormats), SAMPLES);
}

/* Draw through an sRGB view, load the stored values through a UNORM view, copy to a typed image. */
template <UINT SAMPLES> static void Typeless(Test &T)
{
    static const struct
    {
        const char *Name;
        DXGI_FORMAT Group, Linear, Srgb;
    } Groups[] =
    {
        {"R8G8B8A8", DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB},
        {"B8G8R8A8", DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB},
    };
    static const char *const Tiles[] = {"load", "copy", "resolve"};
    static const float Clear[4] = {0.25f, 0.5f, 0.75f, 1};
    /* The two colors in the sRGB encoding, then as linear values for the resolved image. */
    static const float Encoded[3][4] = {{0.5371f, 0.7354f, 0.8808f, 1}, {1, 0.5371f, 0.7354f, 0}};
    static const float Linear[3][4] = {{0.25f, 0.5f, 0.75f, 1}, {1, 0.25f, 0.5f, 0}};
    ID3D11PixelShader *Draw, *Read, *Resolve;
    ID3D11Buffer *Constants[2];
    char Errors[480] = "";

    T.Targets(3 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Draw = Shader(T, "float4 main() : SV_Target { return float4(1, 0.25, 0.5, 0); }\n", "float4", SAMPLES, "NONE");
    Read = Shader(T, ReadPs, "float4", SAMPLES, "NONE");
    Resolve = Shader(T, ReadPs, "float4", SAMPLES, "RESOLVED");
    Constants[0] = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Encoded, sizeof(Encoded));
    Constants[1] = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Linear, sizeof(Linear));
    for (UINT n = 0; n < ARRAYSIZE(Groups) && !T.Bad(); ++n)
    {
        const UINT Bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        if (!QualityLevels(T, Groups[n].Group, SAMPLES) || !QualityLevels(T, Groups[n].Srgb, SAMPLES))
        {
            T.Fail("no %u samples for the typeless or sRGB format of %s", SAMPLES, Groups[n].Name);
            return;
        }
        ID3D11Texture2D *Source = Image(T, Groups[n].Group, SAMPLES, Bind);
        ID3D11Texture2D *Copy = Image(T, Groups[n].Linear, SAMPLES, Bind);
        ID3D11Texture2D *Single = T.Texture(Groups[n].Srgb, SIZE, SIZE, 1, Bind);
        ID3D11RenderTargetView *View = SamplesTarget(T, Source, Groups[n].Srgb);
        ID3D11ShaderResourceView *Views[] = {SamplesView(T, Source, Groups[n].Linear), SamplesView(T, Copy, Groups[n].Linear)};
        ID3D11ShaderResourceView *SingleView = T.Srv(Single);
        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(View, Clear);
        DrawEvenSamples(T, View, NULL, Draw);
        T.Ctx->CopyResource(Copy, Source);
        T.Ctx->ResolveSubresource(Single, 0, Source, 0, Groups[n].Srgb);
        T.Ctx->PSSetConstantBuffers(0, 1, &Constants[0]);
        for (UINT Tile = 0; Tile < 2; ++Tile)
        {
            T.Ctx->PSSetShaderResources(0, 1, &Views[Tile]);
            ReadTo(T, Tile, Read);
        }
        T.Ctx->PSSetConstantBuffers(0, 1, &Constants[1]);
        T.Ctx->PSSetShaderResources(1, 1, &SingleView);
        ReadTo(T, 2, Resolve);
        Judge(T, Groups[n].Name, Tiles, 3, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

/* Write depth and stencil of every second sample, then load both planes of the image and a copy. */
template <UINT SAMPLES> static void DepthPlanes(Test &T)
{
    static const struct
    {
        const char *Name;
        DXGI_FORMAT Group, Depth, ZView, StencilView;
    } Kinds[] =
    {
        {"D16_UNORM", DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_UNKNOWN},
        {"D32_FLOAT", DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN},
        {"D32_FLOAT_S8X24_UINT", DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
         DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT},
        {"D24_UNORM_S8_UINT", DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT,
         DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_X24_TYPELESS_G8_UINT},
    };
    static const char *const Tiles[] = {"load", "copy"};
    static const float Black[4] = {0, 0, 0, 0};
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *State = NULL;
    ID3D11PixelShader *Draw, *Read[2];
    ID3D11Texture2D *Color;
    ID3D11RenderTargetView *View;
    char Errors[480] = "";

    if (!QualityLevels(T, DXGI_FORMAT_R8G8B8A8_UNORM, SAMPLES))
    {
        T.Fail("no %u samples for R8G8B8A8_UNORM", SAMPLES);
        return;
    }
    T.Targets(2 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Draw = Shader(T, "float4 main() : SV_Target { return 1; }\n", "float4", SAMPLES, "NONE");
    Read[0] = Shader(T, DepthPs, "float4", SAMPLES, "NONE");
    Read[1] = Shader(T, DepthPs, "float4", SAMPLES, "STENCIL");
    Color = Image(T, DXGI_FORMAT_R8G8B8A8_UNORM, SAMPLES, D3D11_BIND_RENDER_TARGET);
    View = SamplesTarget(T, Color, DXGI_FORMAT_R8G8B8A8_UNORM);
    Desc.DepthEnable = Desc.StencilEnable = TRUE;
    Desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    Desc.DepthFunc = D3D11_COMPARISON_LESS;
    Desc.StencilReadMask = Desc.StencilWriteMask = 0xff;
    Desc.FrontFace.StencilFailOp = Desc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    Desc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    Desc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    Desc.BackFace = Desc.FrontFace;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &State), "CreateDepthStencilState"))
        return;
    T.Own(State);
    T.Ctx->ClearRenderTargetView(View, Black);
    for (UINT n = 0; n < ARRAYSIZE(Kinds) && !T.Bad(); ++n)
    {
        const bool Stencil = Kinds[n].StencilView != DXGI_FORMAT_UNKNOWN;
        const UINT Bind = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        D3D11_DEPTH_STENCIL_VIEW_DESC DsvDesc = {};
        ID3D11DepthStencilView *Dsv = NULL;
        ID3D11Texture2D *Images[2];

        if (!QualityLevels(T, Kinds[n].Depth, SAMPLES) || !QualityLevels(T, Kinds[n].Group, SAMPLES))
        {
            if (strlen(Errors) + strlen(Kinds[n].Name) + 16 < sizeof(Errors))
                sprintf(Errors + strlen(Errors), " %s:unsupported", Kinds[n].Name);
            continue;
        }
        for (UINT i = 0; i < 2; ++i)
            Images[i] = Image(T, Kinds[n].Group, SAMPLES, Bind);
        DsvDesc.Format = Kinds[n].Depth;
        DsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
        if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilView(Images[0], &DsvDesc, &Dsv), "CreateDepthStencilView"))
            return;
        T.Own(Dsv);
        T.Ctx->ClearDepthStencilView(Dsv, D3D11_CLEAR_DEPTH | (Stencil ? D3D11_CLEAR_STENCIL : 0), 0.75f, 0x5a);
        T.Ctx->OMSetDepthStencilState(State, 0xa5);
        DrawEvenSamples(T, View, Dsv, Draw);
        T.Ctx->OMSetDepthStencilState(NULL, 0);
        T.Ctx->CopyResource(Images[1], Images[0]);
        for (UINT i = 0; i < 2 && !T.Bad(); ++i)
        {
            ID3D11ShaderResourceView *Views[2] = {SamplesView(T, Images[i], Kinds[n].ZView), NULL};

            if (Stencil)
                Views[1] = SamplesView(T, Images[i], Kinds[n].StencilView);
            if (T.Bad())
                return;
            T.Ctx->PSSetShaderResources(0, 2, Views);
            ReadTo(T, i, Read[Stencil]);
        }
        Judge(T, Kinds[n].Name, Tiles, 2, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

/* ------------------------------------------- several targets and slices -- */

static ID3D11Texture2D *Slices(Test &T, DXGI_FORMAT Format, UINT Samples, UINT Count, UINT Bind)
{
    const D3D11_TEXTURE2D_DESC Desc = {SIZE, SIZE, 1, Count, Format, {Samples, 0}, D3D11_USAGE_DEFAULT, Bind, 0, 0};
    ID3D11Texture2D *Texture = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Texture), "CreateTexture2D (multisampled array)"))
        return NULL;
    T.Own(Texture);
    return Texture;
}

static ID3D11ShaderResourceView *SlicesView(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT First, UINT Count)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
    Desc.Texture2DMSArray.FirstArraySlice = First;
    Desc.Texture2DMSArray.ArraySize = Count;
    return T.Srv(Texture, &Desc);
}

static ID3D11RenderTargetView *SlicesTarget(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT First, UINT Count)
{
    D3D11_RENDER_TARGET_VIEW_DESC Desc = {};
    ID3D11RenderTargetView *View = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
    Desc.Texture2DMSArray.FirstArraySlice = First;
    Desc.Texture2DMSArray.ArraySize = Count;
    if (T.Bad() || !T.Check(T.Dev->CreateRenderTargetView(Texture, &Desc, &View), "CreateRenderTargetView (array)"))
        return NULL;
    T.Own(View);
    return View;
}

static ID3D11DepthStencilView *SlicesDepth(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT First, UINT Count)
{
    D3D11_DEPTH_STENCIL_VIEW_DESC Desc = {};
    ID3D11DepthStencilView *View = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
    Desc.Texture2DMSArray.FirstArraySlice = First;
    Desc.Texture2DMSArray.ArraySize = Count;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilView(Texture, &Desc, &View), "CreateDepthStencilView (array)"))
        return NULL;
    T.Own(View);
    return View;
}

/* Depth LESS with writes, stencil always replaced where depth passes. */
static ID3D11DepthStencilState *DepthState(Test &T, D3D11_COMPARISON_FUNC Func)
{
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *State = NULL;

    Desc.DepthEnable = Desc.StencilEnable = TRUE;
    Desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    Desc.DepthFunc = Func;
    Desc.StencilReadMask = Desc.StencilWriteMask = 0xff;
    Desc.FrontFace.StencilFailOp = Desc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    Desc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    Desc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    Desc.BackFace = Desc.FrontFace;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &State), "CreateDepthStencilState"))
        return NULL;
    T.Own(State);
    return State;
}

/* Up to eight targets with formats of different sizes. Every second sample is drawn, then every
 * sample of every target is loaded, and every target resolved. */
template <UINT SAMPLES> static void Mrt(Test &T)
{
    static const DXGI_FORMAT Formats[8] =
    {
        DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM,
        DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM,
    };
    static const struct
    {
        const char *Name;
        UINT Slots;     /* The bound ones. */
        bool Depth, Blend;
    } Runs[] =
    {
        {"two", 0x03, false, false}, {"eight", 0xff, false, false}, {"depth", 0xff, true, false},
        {"gaps", 0x55, true, false}, {"no-first", 0xa6, false, false}, {"blend", 0xff, true, true},
    };
    static const char *const Tiles[] = {"0", "1", "2", "3", "4", "5", "6", "7",
                                        "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7"};
    /* An alpha that is the same after a resolve, which 2 bits could not hold otherwise. */
    static const float Cleared[4] = {0.25f, 0.125f, 0.25f, 1};
    ID3D11Texture2D *Images[8], *Singles[8], *Depth;
    ID3D11RenderTargetView *Targets[8];
    ID3D11ShaderResourceView *Views[8], *SingleViews[8];
    ID3D11DepthStencilView *Dsv;
    ID3D11DepthStencilState *State;
    ID3D11PixelShader *Draw, *Hidden, *Read, *Resolve;
    ID3D11BlendState *Blend = NULL;
    D3D11_BLEND_DESC BlendDesc = {};
    char Errors[480] = "";

    T.Targets(16 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Draw = Shader(T, "struct O { float4 c[8] : SV_Target; };\n"
                     "O main() { O o; for (uint i = 0; i < 8; ++i) o.c[i] = float4((i + 1) / 16.0, 0.5 - i / 16.0, 0.5, 1);\n"
                     "  return o; }\n", "float4", SAMPLES, "NONE");
    Hidden = Shader(T, "struct O { float4 c[8] : SV_Target; };\n"
                       "O main() { O o; for (uint i = 0; i < 8; ++i) o.c[i] = 1; return o; }\n", "float4", SAMPLES, "NONE");
    Read = Shader(T, ReadPs, "float4", SAMPLES, "NONE");
    Resolve = Shader(T, ReadPs, "float4", SAMPLES, "RESOLVED");
    State = DepthState(T, D3D11_COMPARISON_LESS);
    Depth = Image(T, DXGI_FORMAT_D24_UNORM_S8_UINT, SAMPLES, D3D11_BIND_DEPTH_STENCIL);
    for (UINT i = 0; i < 8; ++i)
    {
        const UINT Bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        Images[i] = Image(T, Formats[i], SAMPLES, Bind);
        Targets[i] = SamplesTarget(T, Images[i], Formats[i]);
        Views[i] = SamplesView(T, Images[i], Formats[i]);
        Singles[i] = T.Texture(Formats[i], SIZE, SIZE, 1, Bind);
        SingleViews[i] = T.Srv(Singles[i]);
        BlendDesc.RenderTarget[i].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        BlendDesc.RenderTarget[i].SrcBlend = BlendDesc.RenderTarget[i].DestBlend = D3D11_BLEND_ONE;
        BlendDesc.RenderTarget[i].SrcBlendAlpha = BlendDesc.RenderTarget[i].DestBlendAlpha = D3D11_BLEND_ONE;
        BlendDesc.RenderTarget[i].BlendOp = BlendDesc.RenderTarget[i].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    }
    /* Add in targets 1 and 2, write only red and blue in 4. */
    BlendDesc.IndependentBlendEnable = TRUE;
    BlendDesc.RenderTarget[1].BlendEnable = BlendDesc.RenderTarget[2].BlendEnable = TRUE;
    BlendDesc.RenderTarget[4].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_BLUE;
    if (T.Bad() || !T.Check(T.Dev->CreateBlendState(&BlendDesc, &Blend), "CreateBlendState") ||
        !T.Check(T.Dev->CreateDepthStencilView(Depth, NULL, &Dsv), "CreateDepthStencilView"))
        return;
    T.Own(Blend);
    T.Own(Dsv);
    for (UINT r = 0; r < ARRAYSIZE(Runs) && !T.Bad(); ++r)
    {
        ID3D11RenderTargetView *Bound[8];
        UINT Count = 0;

        for (UINT i = 0; i < 8; ++i)
        {
            T.Ctx->ClearRenderTargetView(Targets[i], Cleared);
            Bound[i] = Runs[r].Slots & (1U << i) ? Targets[i] : NULL;
            if (Bound[i])
                Count = i + 1;
        }
        T.Ctx->ClearDepthStencilView(Dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5f, 0);
        T.Ctx->OMSetRenderTargets(Count, Bound, Runs[r].Depth ? Dsv : NULL);
        T.Ctx->OMSetDepthStencilState(State, 1);
        T.Ctx->OMSetBlendState(Runs[r].Blend ? Blend : NULL, NULL, 0x55);
        T.Ctx->PSSetShader(Draw, NULL, 0);
        T.Viewport(0, 0, DRAWN, SIZE);
        T.Draw(3);
        if (Runs[r].Depth)
        {
            /* Behind the first triangle, in the same samples. */
            const D3D11_VIEWPORT Behind = {0, 0, DRAWN, SIZE, 0.4f, 0.4f};

            T.Ctx->RSSetViewports(1, &Behind);
            T.Ctx->PSSetShader(Hidden, NULL, 0);
            T.Draw(3);
        }
        T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
        T.Ctx->OMSetDepthStencilState(NULL, 0);
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
        for (UINT i = 0; i < 8 && !T.Bad(); ++i)
        {
            float Values[3][4] = {};
            float Drawn[4] = {(i + 1) / 16.0f, 0.5f - i / 16.0f, 0.5f, 1};

            for (UINT c = 0; c < 4; ++c)
            {
                Values[0][c] = Cleared[c];
                Values[1][c] = !Bound[i] || (Runs[r].Blend && i == 4 && c % 2) ? Cleared[c] :
                               !Runs[r].Blend || (i != 1 && i != 2) ? Drawn[c] :
                               i == 2 && c == 3 ? 1.0f : Cleared[c] + Drawn[c];
            }
            ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
            if (T.Bad())
                return;
            T.Ctx->ResolveSubresource(Singles[i], 0, Images[i], 0, Formats[i]);
            T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
            T.Ctx->PSSetShaderResources(0, 1, &Views[i]);
            ReadTo(T, i, Read);
            T.Ctx->PSSetShaderResources(1, 1, &SingleViews[i]);
            ReadTo(T, 8 + i, Resolve);
        }
        ID3D11ShaderResourceView *const None[2] = {};
        T.Ctx->PSSetShaderResources(0, 2, None);
        Judge(T, Runs[r].Name, Tiles, 16, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

#define SLICES 5

/* What the array cases leave in slice s: Drawn in the even samples of the left columns. A view of
 * the slices from FIRST on is read with another slice in every row. */
static const char SlicesPs[] =
    "#ifdef PLANES\n"
    "Texture2DMSArray<float4> Z : register(t0);\n"
    "Texture2DMSArray<uint4> S : register(t1);\n"
    "#else\n"
    "Texture2DMSArray<float4> Samples : register(t0);\n"
    "Texture2DArray<float4> Resolved : register(t0);\n"
    "#endif\n"
    "float4 Slice(uint s, bool drawn) {\n"
    "  return drawn ? float4(s / 8.0, 1 - s / 8.0, 0.5, 1) : s < 3 ? float4(0.25, s / 8.0, 0, 1) : float4(0.75, 0.75, 0.75, 1); }\n"
    "float4 main(float4 p : SV_Position) : SV_Target {\n"
    "  int2 xy = (int2)p.xy % 16;\n"
    "  uint l = (uint)xy.y % (5 - FIRST), s = l + FIRST, i = (uint)(xy.x + xy.y / 4) % COUNT;\n"
    "  bool inside = xy.x < 12, drawn = inside && i % 2 == 0;\n"
    "#ifdef PLANES\n"
    "  uint mask = abs(Z.Load(int3(xy, l), i).x - (drawn ? s / 16.0 : 0.75)) > 0.001 ? 1 : 0;\n"
    "  if (PLANES > 1 && S.Load(int3(xy, l), i).y != (drawn ? 0xa0 + s : 0x5a)) mask += 2;\n"
    "#else\n"
    "#ifdef RESOLVED\n"
    "  float4 v = Resolved.Load(int4(xy, 4 - s, 0));\n"
    "  float4 e = inside ? (Slice(s, false) + Slice(s, true)) / 2 : Slice(s, false);\n"
    "#else\n"
    "  float4 v = Samples.Load(int3(xy, l), i), e = Slice(s, drawn);\n"
    "#endif\n"
    "  uint mask = any(abs(v - e) > 0.01) ? 1 : 0;\n"
    "#endif\n"
    "  return mask ? Color(mask, s, i, 255) : Color(0, 255, 0, 255); }\n";

static ID3D11PixelShader *SliceShader(Test &T, const char *Source, UINT Samples, const char *First, const char *Option,
                                      const char *Value)
{
    const D3D_SHADER_MACRO Macros[] = {{"COUNT", Samples == 8 ? "8" : "4"}, {"FIRST", First}, {Option, Value}, {NULL, NULL}};
    ID3DBlob *Code = T.Compile("ps_4_1", Source, Macros);
    ID3D11PixelShader *Result = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Result),
                            "CreatePixelShader"))
        return NULL;
    T.Own(Result);
    return Result;
}

/* Arrays without layered draws: clears of one and of all slices, draws, copies, loads, resolves. */
template <UINT SAMPLES> static void ColorArrays(Test &T)
{
    static const ColorFormat Formats[] =
    {
        {DXGI_FORMAT_R8G8B8A8_UNORM, "RGBA8"}, {DXGI_FORMAT_R16G16B16A16_FLOAT, "RGBA16F"},
        {DXGI_FORMAT_R10G10B10A2_UNORM, "RGB10A2"},
    };
    static const char *const Tiles[] = {"load", "copy", "resolve"};
    static const float All[4] = {0.75f, 0.75f, 0.75f, 1};
    ID3D11PixelShader *Read[2], *Resolve, *Draw;
    char Errors[480] = "";

    T.Targets(3 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Read[0] = SliceShader(T, SlicesPs, SAMPLES, "1", "NONE", "1");
    Read[1] = SliceShader(T, SlicesPs, SAMPLES, "0", "NONE", "1");
    Resolve = SliceShader(T, SlicesPs, SAMPLES, "0", "RESOLVED", "1");
    Draw = Shader(T, "cbuffer C : register(b0) { float4 Drawn; };\nfloat4 main() : SV_Target { return Drawn; }\n",
                  "float4", SAMPLES, "NONE");
    for (UINT n = 0; n < ARRAYSIZE(Formats) && !T.Bad(); ++n)
    {
        const UINT Bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        const DXGI_FORMAT Format = Formats[n].Format;
        ID3D11Texture2D *Source = Slices(T, Format, SAMPLES, SLICES, Bind), *Copy = Slices(T, Format, SAMPLES, SLICES, Bind);
        ID3D11Texture2D *Single = T.Texture(Format, SIZE, SIZE, SLICES, Bind);
        ID3D11RenderTargetView *View = SlicesTarget(T, Source, Format, 0, SLICES);
        ID3D11ShaderResourceView *Views[3] = {SlicesView(T, Source, Format, 1, SLICES - 1),
                                              SlicesView(T, Copy, Format, 0, SLICES), T.Srv(Single)};

        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(View, All);
        for (UINT s = 0; s < SLICES && !T.Bad(); ++s)
        {
            const float Cleared[4] = {0.25f, s / 8.0f, 0, 1};
            const float Drawn[4] = {s / 8.0f, 1 - s / 8.0f, 0.5f, 1};
            ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Drawn, sizeof(Drawn));
            ID3D11RenderTargetView *One = SlicesTarget(T, Source, Format, s, 1);

            if (T.Bad())
                return;
            if (s < 3)
                T.Ctx->ClearRenderTargetView(One, Cleared);
            T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
            DrawEvenSamples(T, One, NULL, Draw);
        }
        T.Ctx->CopyResource(Copy, Source);
        for (UINT s = 0; s < SLICES; ++s)
            T.Ctx->ResolveSubresource(Single, SLICES - 1 - s, Source, s, Format);
        for (UINT Tile = 0; Tile < 3; ++Tile)
        {
            T.Ctx->PSSetShaderResources(0, 1, &Views[Tile]);
            ReadTo(T, Tile, Tile == 2 ? Resolve : Read[Tile]);
        }
        Judge(T, Formats[n].Name, Tiles, 3, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

static const struct
{
    const char *Name;
    DXGI_FORMAT Group, Depth, ZView, StencilView;
} DepthKinds[] =
{
    {"D16", DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_UNKNOWN},
    {"D32", DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN},
    {"D32S8", DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT,
     DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT},
    {"D24S8", DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT,
     DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DXGI_FORMAT_X24_TYPELESS_G8_UINT},
};

/* The same for depth and stencil, which Direct3D 11 cannot resolve. */
template <UINT SAMPLES> static void DepthArrays(Test &T)
{
    static const char *const Tiles[] = {"load", "copy"};
    ID3D11PixelShader *Read[2][2];
    ID3D11DepthStencilState *State;
    char Errors[480] = "";

    T.Targets(2 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    State = DepthState(T, D3D11_COMPARISON_LESS);
    for (UINT i = 0; i < 4; ++i)
        Read[i / 2][i % 2] = SliceShader(T, SlicesPs, SAMPLES, i % 2 ? "0" : "1", "PLANES", i / 2 ? "2" : "1");
    for (UINT n = 0; n < ARRAYSIZE(DepthKinds) && !T.Bad(); ++n)
    {
        const bool Stencil = DepthKinds[n].StencilView != DXGI_FORMAT_UNKNOWN;
        const UINT Bind = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        ID3D11Texture2D *Images[2] = {Slices(T, DepthKinds[n].Group, SAMPLES, SLICES, Bind),
                                      Slices(T, DepthKinds[n].Group, SAMPLES, SLICES, Bind)};
        ID3D11DepthStencilView *View = SlicesDepth(T, Images[0], DepthKinds[n].Depth, 0, SLICES);

        if (T.Bad())
            return;
        T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH | (Stencil ? D3D11_CLEAR_STENCIL : 0), 0.75f, 0x5a);
        T.Ctx->PSSetShader(NULL, NULL, 0);
        for (UINT s = 0; s < SLICES && !T.Bad(); ++s)
        {
            const D3D11_VIEWPORT Viewport = {0, 0, DRAWN, SIZE, s / 16.0f, s / 16.0f};

            View = SlicesDepth(T, Images[0], DepthKinds[n].Depth, s, 1);
            if (T.Bad())
                return;
            T.Ctx->OMSetRenderTargets(0, NULL, View);
            T.Ctx->OMSetDepthStencilState(State, 0xa0 + s);
            T.Ctx->OMSetBlendState(NULL, NULL, 0x55);
            T.Ctx->RSSetViewports(1, &Viewport);
            T.Draw(3);
        }
        T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
        T.Ctx->OMSetDepthStencilState(NULL, 0);
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
        T.Ctx->CopyResource(Images[1], Images[0]);
        for (UINT i = 0; i < 2; ++i)
        {
            ID3D11ShaderResourceView *Views[2] = {SlicesView(T, Images[i], DepthKinds[n].ZView, 1 - i, SLICES - 1 + i), NULL};

            if (Stencil)
                Views[1] = SlicesView(T, Images[i], DepthKinds[n].StencilView, 1 - i, SLICES - 1 + i);
            if (T.Bad())
                return;
            T.Ctx->PSSetShaderResources(0, 2, Views);
            ReadTo(T, i, Read[Stencil][i]);
        }
        ID3D11ShaderResourceView *const None[2] = {};
        T.Ctx->PSSetShaderResources(0, 2, None);
        Judge(T, DepthKinds[n].Name, Tiles, 2, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

/* A quad of 2 * (layer + 1) columns in every layer, behind the last one. With VIEWPORTS the odd
 * layers take viewport 1, which is half as wide. */
static const char SliceGs[] =
    "struct VO { float4 p : SV_Position; };\n"
    "struct LO { float4 p : SV_Position; float4 c : COLOR; uint layer : SV_RenderTargetArrayIndex;\n"
    "#ifdef VIEWPORTS\n"
    "  uint vp : SV_ViewportArrayIndex;\n"
    "#endif\n"
    "};\n"
    "[maxvertexcount(20)]\n"
    "void main(triangle VO v[3], inout TriangleStream<LO> s) {\n"
    "  LO o;\n"
    "  for (uint l = 0; l < LAYERS; ++l) {\n"
    "    o.layer = l; o.c = float4(l / 8.0, 1 - l / 8.0, 0.5, 1);\n"
    "#ifdef VIEWPORTS\n"
    "    o.vp = l & 1;\n"
    "#endif\n"
    "    for (uint k = 0; k < 4; ++k) {\n"
    "      o.p = float4((k & 1) * (l + 1) * 0.25 - 1, 1 - (k >> 1) * 2.0, 0.25 + l * 0.125, 1); s.Append(o); }\n"
    "    s.RestartStrip();\n"
    "  }\n"
    "}\n";

static const char LayeredPs[] =
    "#ifdef PLANES\n"
    "Texture2DMSArray<float4> Z : register(t0);\n"
    "Texture2DMSArray<uint4> S : register(t1);\n"
    "#else\n"
    "Texture2DMSArray<float4> Samples : register(t0);\n"
    "Texture2DArray<float4> Resolved : register(t0);\n"
    "#endif\n"
    "cbuffer C : register(b0) { uint First, Layers, Passing, Viewports, Swap; };\n"
    "float4 main(float4 p : SV_Position) : SV_Target {\n"
    "  int2 xy = (int2)p.xy % 16;\n"
    "  uint s = (uint)xy.y % 5, i = (uint)(xy.x + xy.y / 4) % COUNT, l = s - First;\n"
    "  bool inside = s >= First && l < Layers && l < Passing &&\n"
    "                xy.x < (int)(l + 1) * (Viewports && (l & 1) ? 1 : 2);\n"
    "  bool drawn = inside && i % 2 == 0;\n"
    "#ifdef PLANES\n"
    "  uint mask = abs(Z.Load(int3(xy, s), i).x - (drawn ? 0.25 + l * 0.125 : 0.5625)) > 0.001 ? 1 : 0;\n"
    "  if (S.Load(int3(xy, s), i).y != (drawn ? 0xa5 : 0x5a)) mask += 2;\n"
    "#else\n"
    "  float4 e = float4(l / 8.0, 1 - l / 8.0, 0.5, 1), c = float4(0.25, 0.25, 0, 0);\n"
    "  if (Swap) e = e.zyxw;\n"
    "#ifdef RESOLVED\n"
    "  float4 v = Resolved.Load(int4(xy, s, 0));\n"
    "  e = inside ? (c + e) / 2 : c;\n"
    "#else\n"
    "  float4 v = Samples.Load(int3(xy, s), i);\n"
    "  e = drawn ? e : c;\n"
    "#endif\n"
    "  uint mask = any(abs(v - e) > 0.01) ? 1 : 0;\n"
    "#endif\n"
    "  return mask ? Color(mask, s, i, 255) : Color(0, 255, 0, 255); }\n";

/* One draw into several slices: colors, depth with stencil, both, and a part of the array. */
template <UINT SAMPLES> static void Layered(Test &T)
{
    static const struct
    {
        const char *Name;
        UINT Colors, First, Layers;
        bool Depth, Viewports;
    } Runs[] =
    {
        {"color", 1, 0, 5, false, false}, {"part", 1, 1, 3, false, false}, {"two", 2, 0, 5, false, false},
        {"viewports", 1, 0, 5, false, true}, {"depth", 0, 0, 5, true, false}, {"all", 2, 1, 4, true, true},
    };
    static const DXGI_FORMAT Formats[2] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT};
    static const char *const Tiles[] = {"load0", "load1", "resolve0", "resolve1", "planes"};
    static const float Cleared[4] = {0.25f, 0.25f, 0, 0};
    const UINT Bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D *Images[2], *Singles[2], *Depth;
    ID3D11RenderTargetView *AllSlices[2];
    ID3D11ShaderResourceView *Views[2], *SingleViews[2], *PlaneViews[2];
    ID3D11DepthStencilView *AllDepth;
    ID3D11PixelShader *Draw, *Read, *Resolve, *Planes;
    ID3D11DepthStencilState *State;
    char Errors[480] = "";

    T.Targets(5 * SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Draw = SliceShader(T, "struct O { float4 a : SV_Target0, b : SV_Target1; };\n"
                          "O main(float4 p : SV_Position, float4 c : COLOR) { O o; o.a = c; o.b = c.zyxw; return o; }\n",
                       SAMPLES, "0", "NONE", "1");
    Read = SliceShader(T, LayeredPs, SAMPLES, "0", "NONE", "1");
    Resolve = SliceShader(T, LayeredPs, SAMPLES, "0", "RESOLVED", "1");
    Planes = SliceShader(T, LayeredPs, SAMPLES, "0", "PLANES", "1");
    State = DepthState(T, D3D11_COMPARISON_LESS);
    for (UINT i = 0; i < 2; ++i)
    {
        Images[i] = Slices(T, Formats[i], SAMPLES, SLICES, Bind);
        AllSlices[i] = SlicesTarget(T, Images[i], Formats[i], 0, SLICES);
        Views[i] = SlicesView(T, Images[i], Formats[i], 0, SLICES);
        Singles[i] = T.Texture(Formats[i], SIZE, SIZE, SLICES, Bind);
        SingleViews[i] = T.Srv(Singles[i]);
    }
    Depth = Slices(T, DepthKinds[3].Group, SAMPLES, SLICES, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
    AllDepth = SlicesDepth(T, Depth, DepthKinds[3].Depth, 0, SLICES);
    PlaneViews[0] = SlicesView(T, Depth, DepthKinds[3].ZView, 0, SLICES);
    PlaneViews[1] = SlicesView(T, Depth, DepthKinds[3].StencilView, 0, SLICES);
    for (UINT r = 0; r < ARRAYSIZE(Runs) && !T.Bad(); ++r)
    {
        const char Digits[2] = {(char)('0' + Runs[r].Layers), 0};
        const D3D_SHADER_MACRO Macros[] = {{"LAYERS", Digits}, {Runs[r].Viewports ? "VIEWPORTS" : "NONE", "1"}, {NULL, NULL}};
        const D3D11_VIEWPORT Viewports[2] = {{0, 0, SIZE, SIZE, 0, 1}, {0, 0, SIZE / 2, SIZE, 0, 1}};
        /* The clear value lets the first three layers pass. */
        const UINT Values[8] = {Runs[r].First, Runs[r].Layers, Runs[r].Depth ? 3U : 8U, Runs[r].Viewports, 0};
        const UINT Swapped[8] = {Values[0], Values[1], Values[2], Values[3], 1};
        ID3D11Buffer *Constants[2] = {T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values)),
                                      T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Swapped, sizeof(Swapped))};
        ID3D11RenderTargetView *Bound[2] = {};
        ID3D11DepthStencilView *Dsv = NULL;
        ID3D11ShaderResourceView *const None[2] = {};

        for (UINT i = 0; i < Runs[r].Colors; ++i)
            Bound[i] = SlicesTarget(T, Images[i], Formats[i], Runs[r].First, Runs[r].Layers);
        if (Runs[r].Depth)
            Dsv = SlicesDepth(T, Depth, DepthKinds[3].Depth, Runs[r].First, Runs[r].Layers);
        T.Gs(SliceGs, Macros);
        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(AllSlices[0], Cleared);
        T.Ctx->ClearRenderTargetView(AllSlices[1], Cleared);
        T.Ctx->ClearDepthStencilView(AllDepth, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.5625f, 0x5a);
        T.Ctx->OMSetRenderTargets(Runs[r].Colors, Bound, Dsv);
        T.Ctx->OMSetDepthStencilState(Dsv ? State : NULL, 0xa5);
        T.Ctx->OMSetBlendState(NULL, NULL, 0x55);
        T.Ctx->PSSetShader(Draw, NULL, 0);
        T.Ctx->RSSetViewports(2, Viewports);
        T.Draw(3);
        T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
        T.Ctx->OMSetDepthStencilState(NULL, 0);
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
        T.Ctx->GSSetShader(NULL, NULL, 0);
        for (UINT i = 0; i < 2; ++i)
        {
            UINT Idle[8] = {0, 0, 0, 0, 0};
            ID3D11Buffer *Buffer = i < Runs[r].Colors ? Constants[i] :
                                   T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Idle, sizeof(Idle));

            if (T.Bad())
                return;
            for (UINT s = 0; s < SLICES; ++s)
                T.Ctx->ResolveSubresource(Singles[i], s, Images[i], s, Formats[i]);
            T.Ctx->PSSetConstantBuffers(0, 1, &Buffer);
            T.Ctx->PSSetShaderResources(0, 1, &Views[i]);
            ReadTo(T, i, Read);
            T.Ctx->PSSetShaderResources(0, 1, &SingleViews[i]);
            ReadTo(T, 2 + i, Resolve);
            if (i == 0 && Dsv == NULL)
            {
                Buffer = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Idle, sizeof(Idle));
                if (T.Bad())
                    return;
            }
            else
                Buffer = Constants[0];
            if (i == 0)
            {
                T.Ctx->PSSetConstantBuffers(0, 1, &Buffer);
                T.Ctx->PSSetShaderResources(0, 2, PlaneViews);
                ReadTo(T, 4, Planes);
            }
            T.Ctx->PSSetShaderResources(0, 2, None);
        }
        Judge(T, Runs[r].Name, Tiles, 5, Errors, sizeof(Errors));
    }
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
}

/* A program that SSH or a service starts may have no desktop that the screen shows. */
static bool HasVisibleDesktop(void)
{
    USEROBJECTFLAGS Flags = {};
    DWORD Bytes = 0;
    HWINSTA Station = GetProcessWindowStation();

    return Station != NULL && GetUserObjectInformationA(Station, UOI_FLAGS, &Flags, sizeof(Flags), &Bytes) &&
           (Flags.dwFlags & WSF_VISIBLE) != 0;
}

/* A chain whose buffers have samples. DXGI resolves each frame into its own image and copies, or
 * for the last two formats converts, that image for the window. The driver sees no other blit. */
static bool PresentSamples(Test &T, HWND Window, const ColorFormat &Format, UINT Samples, bool *Occluded)
{
    DXGI_SWAP_CHAIN_DESC Desc = {};
    IDXGIDevice *Device = NULL;
    IDXGIAdapter *Adapter = NULL;
    IDXGIFactory *Factory = NULL;
    IDXGISwapChain *Chain = NULL;
    ID3D11Texture2D *Buffer = NULL;
    D3D11_TEXTURE2D_DESC Got = {};
    HRESULT Hr;

    Desc.BufferDesc.Width = Desc.BufferDesc.Height = SIZE;
    Desc.BufferDesc.Format = Format.Format;
    Desc.SampleDesc.Count = Samples;
    Desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
    Desc.BufferCount = 1;
    Desc.OutputWindow = Window;
    Desc.Windowed = TRUE;
    Desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    Hr = T.Dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&Device);
    if (SUCCEEDED(Hr))
        Hr = Device->GetAdapter(&Adapter);
    if (SUCCEEDED(Hr))
        Hr = Adapter->GetParent(__uuidof(IDXGIFactory), (void **)&Factory);
    if (SUCCEEDED(Hr))
        Hr = Factory->CreateSwapChain(T.Dev, &Desc, &Chain);
    T.Own(Factory);
    T.Own(Adapter);
    T.Own(Device);
    T.Own(Chain);
    if (!T.Check(Hr, "CreateSwapChain (multisampled)") ||
        !T.Check(Chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&Buffer), "GetBuffer"))
        return false;
    T.Own(Buffer);
    Buffer->GetDesc(&Got);
    if (Got.SampleDesc.Count != Samples)
    {
        T.Fail("the buffer has %u samples, expected %u", Got.SampleDesc.Count, Samples);
        return false;
    }

    static const float Cleared[4] = {0.25f, 0.5f, 0.75f, 1};
    ID3D11RenderTargetView *View = SamplesTarget(T, Buffer, Format.Format);
    ID3D11Texture2D *Single = T.Texture(Format.Format, SIZE, SIZE, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    ID3D11ShaderResourceView *SingleView = T.Srv(Single);
    ID3D11PixelShader *Draw = Shader(T, "float4 main() : SV_Target { return float4(1, 0.25, 0.5, 1); }\n", "float4",
                                     Samples, "NONE");
    if (T.Bad())
        return false;
    for (UINT Frame = 0; Frame < 3; ++Frame)
    {
        T.Ctx->ClearRenderTargetView(View, Cleared);
        DrawEvenSamples(T, View, NULL, Draw);
        /* The buffer has no defined content after Present. */
        T.Ctx->ResolveSubresource(Single, 0, Buffer, 0, Format.Format);
        Hr = Chain->Present(0, 0);
        if (Hr == DXGI_STATUS_OCCLUDED)
        {
            *Occluded = true;
            return false;
        }
        if (!T.Check(Hr, "Present"))
            return false;
    }
    T.Ctx->PSSetShaderResources(1, 1, &SingleView);
    return true;
}

template <UINT SAMPLES> static void SwapChain(Test &T)
{
    static const ColorFormat Formats[] =
    {
        {DXGI_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"}, {DXGI_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM"},
        {DXGI_FORMAT_R10G10B10A2_UNORM, "R10G10B10A2_UNORM"}, {DXGI_FORMAT_R16G16B16A16_FLOAT, "R16G16B16A16_FLOAT"},
    };
    static const float Values[3][4] = {{0.25f, 0.5f, 0.75f, 1}, {1, 0.25f, 0.5f, 1}};
    static const char *const Tiles[] = {"resolve"};
    ID3D11PixelShader *Resolve;
    ID3D11Buffer *Constants;
    char Errors[480] = "";
    bool Occluded = false;
    HWND Window;

    if (!HasVisibleDesktop())
    {
        T.Skip("the program has no visible desktop, so nothing can be presented; start it in the logon session");
        return;
    }
    T.Targets(SIZE, SIZE);
    T.Vs(TriangleVs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Resolve = Shader(T, ReadPs, "float4", SAMPLES, "RESOLVED");
    Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
    if (T.Bad())
        return;
    Window = CreateWindowExA(WS_EX_TOPMOST | WS_EX_NOACTIVATE, "STATIC", "ps4d3d11test", WS_POPUP | WS_VISIBLE, 0, 0,
                             SIZE, SIZE, NULL, NULL, NULL, NULL);
    if (Window == NULL)
    {
        T.Fail("CreateWindowEx failed with error %lu", GetLastError());
        return;
    }
    for (UINT n = 0; n < ARRAYSIZE(Formats) && !T.Bad(); ++n)
    {
        if (!QualityLevels(T, Formats[n].Format, SAMPLES))
        {
            sprintf(Errors + strlen(Errors), " %s:unsupported", Formats[n].Name);
            continue;
        }
        if (!PresentSamples(T, Window, Formats[n], SAMPLES, &Occluded))
            break;
        T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
        ReadTo(T, 0, Resolve);
        Judge(T, Formats[n].Name, Tiles, 1, Errors, sizeof(Errors));
    }
    DestroyWindow(Window);
    /* A wrong buffer counts even if a later Present found the window hidden. */
    if (Errors[0])
        T.Fail("%u samples:%s", SAMPLES, Errors);
    else if (Occluded)
        T.Skip("the window is not visible, so nothing was presented");
}

#define TARGETS (GATE_MSAA | GATE_MSAA_DEPTH | GATE_MSAA_TARGETS)

const Case MsaaCases[] =
{
    {"msaa_4x_color", GATE_MSAA, Base<4>, "clear, draw, load, copy and resolve 18 formats with 4 samples"},
    {"msaa_8x_color", GATE_MSAA, Base<8>, "same, 17 formats with 8 samples"},
    {"msaa_4x_more_formats", GATE_MSAA | GATE_MSAA_FORMATS, More<4>, "same for SNORM, the other integers, A8 and BGRA8 sRGB"},
    {"msaa_8x_more_formats", GATE_MSAA | GATE_MSAA_FORMATS, More<8>, "same, 8 samples"},
    {"msaa_4x_opaque_formats", GATE_MSAA | GATE_MSAA_FORMATS | GATE_MSAA_OPAQUE, Opaque<4>, "same for B5G6R5 and B8G8R8X8"},
    {"msaa_8x_opaque_formats", GATE_MSAA | GATE_MSAA_FORMATS | GATE_MSAA_OPAQUE, Opaque<8>, "same, 8 samples"},
    {"msaa_4x_typeless", GATE_MSAA | GATE_MSAA_FORMATS, Typeless<4>, "sRGB and UNORM views of one typeless image"},
    {"msaa_8x_typeless", GATE_MSAA | GATE_MSAA_FORMATS, Typeless<8>, "same, 8 samples"},
    {"msaa_4x_depth_planes", GATE_MSAA | GATE_MSAA_DEPTH, DepthPlanes<4>, "load and copy depth and stencil with 4 samples"},
    {"msaa_8x_depth_planes", GATE_MSAA | GATE_MSAA_DEPTH, DepthPlanes<8>, "same, 8 samples"},
    {"msaa_4x_swap_chain", GATE_MSAA, SwapChain<4>, "present from buffers with 4 samples in a window"},
    {"msaa_8x_swap_chain", GATE_MSAA, SwapChain<8>, "same, 8 samples"},
    /* The riskiest last: several targets, then slices, then one record for each slice. */
    {"msaa_4x_mrt", TARGETS, Mrt<4>, "two to eight targets with 4 samples, depth, gaps, blending"},
    {"msaa_8x_mrt", TARGETS, Mrt<8>, "same, 8 samples"},
    {"msaa_4x_color_array", TARGETS, ColorArrays<4>, "clear, draw, copy, load and resolve slices with 4 samples"},
    {"msaa_8x_color_array", TARGETS, ColorArrays<8>, "same, 8 samples"},
    {"msaa_4x_depth_array", TARGETS, DepthArrays<4>, "clear, draw, copy and load slices of depth and stencil"},
    {"msaa_8x_depth_array", TARGETS, DepthArrays<8>, "same, 8 samples"},
    {"msaa_4x_layers", TARGETS | GS, Layered<4>, "a geometry shader selects slices with 4 samples"},
    {"msaa_8x_layers", TARGETS | GS, Layered<8>, "same, 8 samples"},
};
const UINT MsaaCaseCount = ARRAYSIZE(MsaaCases);
