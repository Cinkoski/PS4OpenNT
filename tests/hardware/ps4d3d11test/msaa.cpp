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
};
const UINT MsaaCaseCount = ARRAYSIZE(MsaaCases);
