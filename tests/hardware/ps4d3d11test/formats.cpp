/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Every use that CheckFormatSupport reports for a DXGI format, with readback
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * One case tests one use for all formats that report it. The processor encodes and decodes the
 * texels itself, so a pair of driver errors that cancel out still fails. Uses that no feature level
 * allows, such as vertices of A8_UNORM, stay out even if CheckFormatSupport reports them. A failure names the format.
 * msaa.cpp tests samples, and fl11.cpp tests BC6H and BC7.
 */
#include "test.h"
#include <math.h>

enum Kind { UNORM, SNORM, UINT_, SINT_, FLOAT_, SRGB, SHAREDEXP };
enum { EDGE_X = 8, EDGE_Y = 4, TEXELS = EDGE_X * EDGE_Y };

struct Format
{
    DXGI_FORMAT Dxgi, Typeless;
    const char *Name;
    enum Kind Kind;
    UINT Bytes;
    BYTE Bits[4], Position[4];  /* Of red, green, blue and alpha in the texel; 0 bits: no such channel. */
    /* What feature level 10_0 requires, and what 10_1 adds: L Load, S Sample, G Gather, R render target,
     * B blending, V vertex, I index and F typed buffer, M GenerateMips. */
    const char *Level100, *Level101;
};

#define UINT_FORMAT UINT_
#define SINT_FORMAT SINT_
#define FLOAT_FORMAT FLOAT_
#define UNORM_FORMAT UNORM
#define SNORM_FORMAT SNORM
#define SRGB_FORMAT SRGB
#define SHAREDEXP_FORMAT SHAREDEXP
#define F(Name, Typeless, Type, Bytes, Rb, Gb, Bb, Ab, Rp, Gp, Bp, Ap, Level100, Level101) \
    {DXGI_FORMAT_##Name, DXGI_FORMAT_##Typeless, #Name, Type##_FORMAT, Bytes, \
     {Rb, Gb, Bb, Ab}, {Rp, Gp, Bp, Ap}, Level100, Level101}
static const Format Formats[] =
{
    F(R32G32B32A32_FLOAT, R32G32B32A32_TYPELESS, FLOAT, 16, 32, 32, 32, 32, 0, 32, 64, 96, "LRBVFM", "S"),
    F(R32G32B32A32_UINT, R32G32B32A32_TYPELESS, UINT, 16, 32, 32, 32, 32, 0, 32, 64, 96, "LRVF", ""),
    F(R32G32B32A32_SINT, R32G32B32A32_TYPELESS, SINT, 16, 32, 32, 32, 32, 0, 32, 64, 96, "LRVF", ""),
    F(R16G16B16A16_FLOAT, R16G16B16A16_TYPELESS, FLOAT, 8, 16, 16, 16, 16, 0, 16, 32, 48, "LSRBVFM", ""),
    F(R16G16B16A16_UNORM, R16G16B16A16_TYPELESS, UNORM, 8, 16, 16, 16, 16, 0, 16, 32, 48, "LSRVFM", "B"),
    F(R16G16B16A16_UINT, R16G16B16A16_TYPELESS, UINT, 8, 16, 16, 16, 16, 0, 16, 32, 48, "LRVF", ""),
    F(R16G16B16A16_SNORM, R16G16B16A16_TYPELESS, SNORM, 8, 16, 16, 16, 16, 0, 16, 32, 48, "LSRVFM", "B"),
    F(R16G16B16A16_SINT, R16G16B16A16_TYPELESS, SINT, 8, 16, 16, 16, 16, 0, 16, 32, 48, "LRVF", ""),
    F(R32G32_FLOAT, R32G32_TYPELESS, FLOAT, 8, 32, 32, 0, 0, 0, 32, 0, 0, "LRBVFM", "S"),
    F(R32G32_UINT, R32G32_TYPELESS, UINT, 8, 32, 32, 0, 0, 0, 32, 0, 0, "LRVF", ""),
    F(R32G32_SINT, R32G32_TYPELESS, SINT, 8, 32, 32, 0, 0, 0, 32, 0, 0, "LRVF", ""),
    F(R10G10B10A2_UNORM, R10G10B10A2_TYPELESS, UNORM, 4, 10, 10, 10, 2, 0, 10, 20, 30, "LSRBVFM", ""),
    F(R10G10B10A2_UINT, R10G10B10A2_TYPELESS, UINT, 4, 10, 10, 10, 2, 0, 10, 20, 30, "LRVF", ""),
    F(R11G11B10_FLOAT, UNKNOWN, FLOAT, 4, 11, 11, 10, 0, 0, 11, 22, 0, "LSRBVFM", ""),
    F(R8G8B8A8_UNORM, R8G8B8A8_TYPELESS, UNORM, 4, 8, 8, 8, 8, 0, 8, 16, 24, "LSRBVFM", ""),
    F(R8G8B8A8_UNORM_SRGB, R8G8B8A8_TYPELESS, SRGB, 4, 8, 8, 8, 8, 0, 8, 16, 24, "LSRBM", ""),
    F(R8G8B8A8_UINT, R8G8B8A8_TYPELESS, UINT, 4, 8, 8, 8, 8, 0, 8, 16, 24, "LRVF", ""),
    F(R8G8B8A8_SNORM, R8G8B8A8_TYPELESS, SNORM, 4, 8, 8, 8, 8, 0, 8, 16, 24, "LSRVFM", "B"),
    F(R8G8B8A8_SINT, R8G8B8A8_TYPELESS, SINT, 4, 8, 8, 8, 8, 0, 8, 16, 24, "LRVF", ""),
    F(R16G16_FLOAT, R16G16_TYPELESS, FLOAT, 4, 16, 16, 0, 0, 0, 16, 0, 0, "LSRBVFM", ""),
    F(R16G16_UNORM, R16G16_TYPELESS, UNORM, 4, 16, 16, 0, 0, 0, 16, 0, 0, "LSRVFM", "B"),
    F(R16G16_UINT, R16G16_TYPELESS, UINT, 4, 16, 16, 0, 0, 0, 16, 0, 0, "LRVF", ""),
    F(R16G16_SNORM, R16G16_TYPELESS, SNORM, 4, 16, 16, 0, 0, 0, 16, 0, 0, "LSRVFM", "B"),
    F(R16G16_SINT, R16G16_TYPELESS, SINT, 4, 16, 16, 0, 0, 0, 16, 0, 0, "LRVF", ""),
    F(R32_FLOAT, R32_TYPELESS, FLOAT, 4, 32, 0, 0, 0, 0, 0, 0, 0, "LRBVFM", "SG"),
    F(R32_UINT, R32_TYPELESS, UINT, 4, 32, 0, 0, 0, 0, 0, 0, 0, "LRVIF", ""),
    F(R32_SINT, R32_TYPELESS, SINT, 4, 32, 0, 0, 0, 0, 0, 0, 0, "LRVF", ""),
    F(R8G8_UNORM, R8G8_TYPELESS, UNORM, 2, 8, 8, 0, 0, 0, 8, 0, 0, "LSRBVFM", ""),
    F(R8G8_UINT, R8G8_TYPELESS, UINT, 2, 8, 8, 0, 0, 0, 8, 0, 0, "LRVF", ""),
    F(R8G8_SNORM, R8G8_TYPELESS, SNORM, 2, 8, 8, 0, 0, 0, 8, 0, 0, "LSRVFM", "B"),
    F(R8G8_SINT, R8G8_TYPELESS, SINT, 2, 8, 8, 0, 0, 0, 8, 0, 0, "LRVF", ""),
    F(R16_FLOAT, R16_TYPELESS, FLOAT, 2, 16, 0, 0, 0, 0, 0, 0, 0, "LSRBVFM", "G"),
    F(R16_UNORM, R16_TYPELESS, UNORM, 2, 16, 0, 0, 0, 0, 0, 0, 0, "LSRVFM", "GB"),
    F(R16_UINT, R16_TYPELESS, UINT, 2, 16, 0, 0, 0, 0, 0, 0, 0, "LRVIF", ""),
    F(R16_SNORM, R16_TYPELESS, SNORM, 2, 16, 0, 0, 0, 0, 0, 0, 0, "LSRVFM", "GB"),
    F(R16_SINT, R16_TYPELESS, SINT, 2, 16, 0, 0, 0, 0, 0, 0, 0, "LRVF", ""),
    F(R8_UNORM, R8_TYPELESS, UNORM, 1, 8, 0, 0, 0, 0, 0, 0, 0, "LSRBVFM", "G"),
    F(R8_UINT, R8_TYPELESS, UINT, 1, 8, 0, 0, 0, 0, 0, 0, 0, "LRVF", ""),
    F(R8_SNORM, R8_TYPELESS, SNORM, 1, 8, 0, 0, 0, 0, 0, 0, 0, "LSRVFM", "GB"),
    F(R8_SINT, R8_TYPELESS, SINT, 1, 8, 0, 0, 0, 0, 0, 0, 0, "LRVF", ""),
    F(A8_UNORM, UNKNOWN, UNORM, 1, 0, 0, 0, 8, 0, 0, 0, 0, "LSRBM", ""),
    F(R9G9B9E5_SHAREDEXP, UNKNOWN, SHAREDEXP, 4, 9, 9, 9, 0, 0, 9, 18, 0, "LS", ""),
    F(B5G6R5_UNORM, UNKNOWN, UNORM, 2, 5, 6, 5, 0, 11, 5, 0, 0, "LSRBM", ""),
    F(B5G5R5A1_UNORM, UNKNOWN, UNORM, 2, 5, 5, 5, 1, 10, 5, 0, 15, "LS", ""),
    F(B8G8R8A8_UNORM, B8G8R8A8_TYPELESS, UNORM, 4, 8, 8, 8, 8, 16, 8, 0, 24, "LSRBVFM", ""),
    F(B8G8R8X8_UNORM, B8G8R8X8_TYPELESS, UNORM, 4, 8, 8, 8, 0, 16, 8, 0, 0, "LSRBVFM", ""),
    F(B8G8R8A8_UNORM_SRGB, B8G8R8A8_TYPELESS, SRGB, 4, 8, 8, 8, 8, 16, 8, 0, 24, "LSRBM", ""),
    F(B8G8R8X8_UNORM_SRGB, B8G8R8X8_TYPELESS, SRGB, 4, 8, 8, 8, 0, 16, 8, 0, 0, "LSRBM", ""),
    F(B4G4R4A4_UNORM, UNKNOWN, UNORM, 2, 4, 4, 4, 4, 8, 4, 0, 12, "LS", ""),
};

/* Textures of these need GfxTextureFormats. */
static const Format Rgb32[] =
{
    F(R32G32B32_FLOAT, R32G32B32_TYPELESS, FLOAT, 12, 32, 32, 32, 0, 0, 32, 64, 0, "LVF", ""),
    F(R32G32B32_UINT, R32G32B32_TYPELESS, UINT, 12, 32, 32, 32, 0, 0, 32, 64, 0, "LVF", ""),
    F(R32G32B32_SINT, R32G32B32_TYPELESS, SINT, 12, 32, 32, 32, 0, 0, 32, 64, 0, "LVF", ""),
};

static const struct
{
    char Letter;
    UINT Bits;
} Uses[] =
{
    {'L', D3D11_FORMAT_SUPPORT_SHADER_LOAD}, {'S', D3D11_FORMAT_SUPPORT_SHADER_SAMPLE},
    {'G', D3D11_FORMAT_SUPPORT_SHADER_GATHER}, {'R', D3D11_FORMAT_SUPPORT_RENDER_TARGET},
    {'B', D3D11_FORMAT_SUPPORT_BLENDABLE}, {'V', D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER},
    {'I', D3D11_FORMAT_SUPPORT_IA_INDEX_BUFFER}, {'F', D3D11_FORMAT_SUPPORT_BUFFER},
    {'M', D3D11_FORMAT_SUPPORT_MIP | D3D11_FORMAT_SUPPORT_MIP_AUTOGEN},
};

/* --------------------------------------------------------------- texels -- */

union Value
{
    float f;
    UINT u;
};

static UINT Mask(UINT Bits) { return Bits >= 32 ? ~0U : (1U << Bits) - 1; }

static UINT Noise(UINT i)
{
    i = (i ^ 0x9e3779b9U) * 0x85ebca6bU;
    i = (i ^ i >> 13) * 0xc2b2ae35U;
    return i ^ i >> 16;
}

static UINT GetBits(const BYTE *Texel, UINT Position, UINT Bits)
{
    UINT Result = 0;

    for (UINT i = 0; i < Bits; ++i)
        Result |= (UINT)(Texel[(Position + i) / 8] >> (Position + i) % 8 & 1) << i;
    return Result;
}

static void SetBits(BYTE *Texel, UINT Position, UINT Bits, UINT Code)
{
    for (UINT i = 0; i < Bits; ++i)
        if (Code >> i & 1)
            Texel[(Position + i) / 8] |= (BYTE)(1 << (Position + i) % 8);
}

/* A float of 10, 11, 16 or 32 bits. The values of the cases are all normal numbers or zero. */
static float SmallFloat(UINT Code, UINT Bits)
{
    const UINT Mantissa = Bits == 16 ? 10 : Bits - 5;
    Value v;

    if (Bits == 32)
    {
        v.u = Code;
        return v.f;
    }
    const float Sign = Bits == 16 && Code >> 15 ? -1.0f : 1.0f;
    const int Exponent = (int)(Code >> Mantissa & 31);
    const float Fraction = (float)(Code & Mask(Mantissa)) / (float)(1U << Mantissa);
    return Exponent ? Sign * (float)ldexp(1.0f + Fraction, Exponent - 15) : Sign * (float)ldexp(Fraction, -14);
}

static UINT FloatCode(float Number, UINT Bits)
{
    const UINT Mantissa = Bits == 16 ? 10 : Bits - 5;
    Value v;

    v.f = Number;
    if (Bits == 32)
        return v.u;
    if (Number == 0.0f)
        return 0;
    return (Bits == 16 ? v.u >> 31 << 15 : 0) | ((v.u >> 23 & 255) - 112) << Mantissa |
           (v.u & 0x7fffff) >> (23 - Mantissa);
}

static float FromSrgb(float c) { return c <= 0.04045f ? c / 12.92f : (float)pow((c + 0.055f) / 1.055f, 2.4f); }
static float ToSrgb(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * (float)pow(c, 1 / 2.4f) - 0.055f; }

static bool Integer(const Format &F) { return F.Kind == UINT_ || F.Kind == SINT_; }
static bool Linear(const Format &F, UINT Channel) { return F.Kind != SRGB || Channel == 3; }

static Value Decode(const Format &F, UINT Channel, const BYTE *Texel)
{
    const UINT Bits = F.Bits[Channel], Code = GetBits(Texel, F.Position[Channel], Bits);
    const int Signed = Bits ? (int)(Code << (32 - Bits)) >> (32 - Bits) : 0;
    Value v;

    if (!Bits)
    {
        v.u = Channel == 3;
        if (!Integer(F))
            v.f = Channel == 3 ? 1.0f : 0.0f;
        return v;
    }
    switch (F.Kind)
    {
        case UINT_: v.u = Code; break;
        case SINT_: v.u = (UINT)Signed; break;
        case FLOAT_: v.f = SmallFloat(Code, Bits); break;
        case SHAREDEXP: v.f = (float)ldexp((float)Code, (int)GetBits(Texel, 27, 5) - 24); break;
        case SNORM: v.f = Signed < -(int)Mask(Bits - 1) ? -1.0f : (float)Signed / (float)Mask(Bits - 1); break;
        default:
            v.f = (float)((double)Code / Mask(Bits));
            if (!Linear(F, Channel))
                v.f = FromSrgb(v.f);
    }
    return v;
}

/* Values that each format holds exactly. Half: twice the value is in range too. */
static UINT Code(const Format &F, UINT Channel, UINT Seed, bool Half)
{
    static const float Numbers[] = {0, 1, 0.5f, 2, 0.25f, 1.5f, 3, 100};
    const UINT Bits = F.Bits[Channel], Random = Noise(Seed * 4 + Channel), Case = Seed % TEXELS;
    UINT Max = Mask(Bits);

    if (F.Kind == FLOAT_)
    {
        const float Number = Numbers[Random % (Half ? 6 : 8)];
        return FloatCode(Bits >= 16 && (Random & 64) ? -Number : Number, Bits);
    }
    if (F.Kind == SNORM)
    {
        Max >>= Half ? 2 : 1;
        const int Number = Case == 1 ? (int)Max : Case == 2 ? -(int)Max : (int)(Random % (2 * Max + 1)) - (int)Max;
        return (UINT)Number & Mask(Bits);
    }
    if (Half)
        Max >>= 1;
    return Case == 0 ? 0 : Case == 1 ? Max : Random & Max;
}

static BYTE *Image(Test &T, const Format &F, UINT Seed, UINT Count = TEXELS, bool Half = false)
{
    BYTE *Data = (BYTE *)T.Memory(Count * F.Bytes);

    for (UINT i = 0; i < Count; ++i)
    {
        for (UINT c = 0; c < 4; ++c)
            SetBits(Data + i * F.Bytes, F.Position[c], F.Bits[c], Code(F, c, Seed + i, Half));
        if (F.Kind == SHAREDEXP)
            SetBits(Data + i * F.Bytes, 27, 5, 12 + Noise(Seed + i) % 8);
    }
    return Data;
}

/* ------------------------------------------------------------- failures -- */

/* Puts the name of the format in front of the message. */
static bool Blame(Test &T, const char *Name)
{
    char Message[sizeof(T.Message)];

    if (T.Status != 1)
        return T.Bad();
    memcpy(Message, T.Message, sizeof(Message));
    _snprintf(T.Message, sizeof(T.Message) - 1, "%s: %s", Name, Message);
    return true;
}

static UINT Support(Test &T, DXGI_FORMAT Format)
{
    UINT Result = 0;

    if (FAILED(T.Dev->CheckFormatSupport(Format, &Result)))
        Result = 0;
    return Result;
}

/* What a shader read, as bits of four 32-bit numbers per texel. */
static void ExpectValues(Test &T, const Format &F, const BYTE *Data, UINT Stride, ID3D11Texture2D *Got, const char *What)
{
    const Value *Values = (const Value *)T.ReadTexels(Got, 0, EDGE_X, EDGE_Y, 1, 16);

    if (T.Bad())
        return;
    for (UINT i = 0; i < TEXELS; ++i)
        for (UINT c = 0; c < 4; ++c)
        {
            const Value Want = Decode(F, c, Data + i * Stride), Have = Values[i * 4 + c];

            if (Integer(F))
            {
                if (Have.u != Want.u)
                    return T.Fail("%s: texel %u channel %u is %u, expected %u", What, i, c, Have.u, Want.u);
            }
            else if (!(fabs(Have.f - Want.f) <= (Linear(F, c) ? 1e-6f : 0.002f)))
                return T.Fail("%s: texel %u channel %u is %g, expected %g", What, i, c, Have.f, Want.f);
        }
}

/* The codes in memory, apart from bits that belong to no channel. */
/* Slack is for blending, which also loses the sign of -0 + -0 on the PS4. */
static void ExpectCodes(Test &T, const Format &F, const BYTE *Want, const BYTE *Have, UINT Count, UINT Slack,
                        const char *What)
{
    if (T.Bad())
        return;
    for (UINT i = 0; i < Count; ++i)
        for (UINT c = 0; c < 4; ++c)
        {
            const UINT w = GetBits(Want + i * F.Bytes, F.Position[c], F.Bits[c]);
            const UINT h = GetBits(Have + i * F.Bytes, F.Position[c], F.Bits[c]);
            const UINT Off = (h - w) & Mask(F.Bits[c]), Limit = Linear(F, c) ? Slack : Slack + 1;

            if (Slack && F.Kind == FLOAT_ && F.Bits[c] >= 16 && !((w | h) << 1 & Mask(F.Bits[c])))
                continue;
            if (Off > Limit && Off < Mask(F.Bits[c]) - Limit + 1)
                return T.Fail("%s: texel %u channel %u has code 0x%x, expected 0x%x", What, i, c, h, w);
        }
}

/* -------------------------------------------------------------- shaders -- */

static const char *const Types[] = {"float4", "uint4", "int4"};
static UINT TypeOf(const Format &F) { return F.Kind == UINT_ ? 1 : F.Kind == SINT_ ? 2 : 0; }

/* Pixel shaders for the three kinds of formats, with TYPE and BITS for the conversions. */
struct Shaders
{
    ID3D11PixelShader *Ps[3];

    Shaders(Test &T, const char *Source, const char *Profile = "ps_4_0")
    {
        for (UINT i = 0; i < 3; ++i)
        {
            char *Text = (char *)T.Memory(strlen(Source) + 256);

            sprintf(Text, "#define TYPE %s\n#define BITS(x) %s(x)\n#define VALUE(x) %s(x)\n%s", Types[i],
                    i ? "uint4" : "asuint", i ? "TYPE" : "asfloat", Source);
            Ps[i] = T.Ps(Text, Profile);
        }
    }
    void Use(Test &T, const Format &F) const
    {
        if (!T.Bad())
            T.Ctx->PSSetShader(Ps[TypeOf(F)], NULL, 0);
    }
};

/* One triangle over the viewport. */
static void Cover(Test &T)
{
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position {\n"
         "  return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.75, 1); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

static void Attach(Test &T, ID3D11RenderTargetView *View)
{
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &View, NULL);
    T.Viewport(0, 0, EDGE_X, EDGE_Y);
}

/* The target for the bits that a shader reads. */
static ID3D11Texture2D *BitsTarget(Test &T)
{
    ID3D11Texture2D *Result = T.Texture(DXGI_FORMAT_R32G32B32A32_UINT, EDGE_X, EDGE_Y, 1, D3D11_BIND_RENDER_TARGET);

    T.W = EDGE_X;
    T.H = EDGE_Y;
    Attach(T, T.Rtv(Result));
    return Result;
}

static void PsView(Test &T, UINT Slot, ID3D11ShaderResourceView *View)
{
    if (!T.Bad())
        T.Ctx->PSSetShaderResources(Slot, 1, &View);
}

static ID3D11ShaderResourceView *View2d(Test &T, ID3D11Resource *Texture, DXGI_FORMAT Format)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    Desc.Texture2D.MipLevels = 1;
    return T.Srv(Texture, &Desc);
}

static ID3D11RenderTargetView *TargetOf(Test &T, ID3D11Resource *Texture, DXGI_FORMAT Format)
{
    D3D11_RENDER_TARGET_VIEW_DESC Desc = {};
    ID3D11RenderTargetView *Result = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    if (T.Bad() || !T.Check(T.Dev->CreateRenderTargetView(Texture, &Desc, &Result), "CreateRenderTargetView"))
        return NULL;
    T.Own(Result);
    return Result;
}

/* ---------------------------------------------------------------- cases -- */

static void Report(Test &T)
{
    const bool Level101 = T.Dev->GetFeatureLevel() >= D3D_FEATURE_LEVEL_10_1;

    for (UINT i = 0; i < ARRAYSIZE(Formats); ++i)
        for (UINT u = 0; u < ARRAYSIZE(Uses); ++u)
            if ((strchr(Formats[i].Level100, Uses[u].Letter) || (Level101 && strchr(Formats[i].Level101, Uses[u].Letter))) &&
                (Support(T, Formats[i].Dxgi) & Uses[u].Bits) != Uses[u].Bits)
                return T.Fail("%s: support 0x%08x lacks 0x%08x, which the feature level requires", Formats[i].Name,
                              Support(T, Formats[i].Dxgi), Uses[u].Bits);
}

static const char LoadPs[] =
    "Texture2D<TYPE> t : register(t0);\n"
    "uint4 main(float4 p : SV_Position) : SV_Target { return BITS(t.Load(int3(p.xy, 0))); }\n";

static void LoadFormats(Test &T, const Format *List, UINT Count, bool Typeless)
{
    ID3D11Texture2D *Target = BitsTarget(T);
    Shaders Load(T, LoadPs);

    Cover(T);
    for (UINT i = 0; i < Count && !T.Bad(); ++i)
    {
        const Format &F = List[i];

        if ((Typeless && F.Typeless == DXGI_FORMAT_UNKNOWN) || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_SHADER_LOAD))
            continue;
        BYTE *Data = Image(T, F, i * 97);
        PsView(T, 0, View2d(T, T.Texture(Typeless ? F.Typeless : F.Dxgi, EDGE_X, EDGE_Y, 1, D3D11_BIND_SHADER_RESOURCE,
                                         Data, EDGE_X * F.Bytes), F.Dxgi));
        Load.Use(T, F);
        T.Draw(3);
        ExpectValues(T, F, Data, F.Bytes, Target, "Load");
        Blame(T, F.Name);
    }
}

static void Load(Test &T) { LoadFormats(T, Formats, ARRAYSIZE(Formats), false); }
static void LoadCast(Test &T) { LoadFormats(T, Formats, ARRAYSIZE(Formats), true); }

/* The mean of two texels, and the red channel of four. */
static void Filter(Test &T, bool Gather)
{
    ID3D11Texture2D *Target = BitsTarget(T);
    ID3D11SamplerState *Linear = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR);

    if (Gather && T.Dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_10_1)
        return T.Skip("needs feature level 10_1");
    if (T.Bad())
        return;
    T.Ctx->PSSetSamplers(0, 1, &Linear);
    Cover(T);
    T.Ps(Gather ?
         "Texture2D t : register(t0); SamplerState s : register(s0);\n"
         "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.Gather(s, float2(0.5, 0.5))); }\n" :
         "Texture2D t : register(t0); SamplerState s : register(s0);\n"
         "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.SampleLevel(s, float2(0.5, 0.25), 0)); }\n",
         Gather ? "ps_4_1" : "ps_4_0");
    for (UINT i = 0; i < ARRAYSIZE(Formats) && !T.Bad(); ++i)
    {
        const Format &F = Formats[i];

        if (Integer(F) || !(Support(T, F.Dxgi) & (Gather ? D3D11_FORMAT_SUPPORT_SHADER_GATHER : D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)))
            continue;
        BYTE *Data = Image(T, F, i * 97 + 3, 4);
        PsView(T, 0, T.Srv(T.Texture(F.Dxgi, 2, 2, 1, D3D11_BIND_SHADER_RESOURCE, Data, 2 * F.Bytes)));
        T.Draw(3);
        const Value *Got = (const Value *)T.ReadTexels(Target, 0, EDGE_X, EDGE_Y, 1, 16);
        for (UINT c = 0; c < 4 && !T.Bad(); ++c)
        {
            static const UINT Order[4] = {2, 3, 1, 0};
            const float Want = Gather ? Decode(F, 0, Data + Order[c] * F.Bytes).f :
                (Decode(F, c, Data).f + Decode(F, c, Data + F.Bytes).f) / 2;

            if (!(fabs(Got[c].f - Want) <= 0.002f * (1 + fabs(Want))))
                T.Fail("channel %u is %g, expected %g", c, Got[c].f, Want);
        }
        Blame(T, F.Name);
    }
}

static void Sample(Test &T) { Filter(T, false); }
static void Gather(Test &T) { Filter(T, true); }

static const char RenderPs[] =
    "cbuffer Values : register(b0) { uint4 v[32]; };\n"
    "TYPE main(float4 p : SV_Position) : SV_Target { return VALUE(v[(uint)p.y * 8 + (uint)p.x]); }\n";

static ID3D11Buffer *Values(Test &T, const Format &F, const BYTE *Data)
{
    Value Result[TEXELS][4];

    for (UINT i = 0; i < TEXELS; ++i)
        for (UINT c = 0; c < 4; ++c)
            Result[i][c] = Decode(F, c, Data + i * F.Bytes);
    return T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Result, sizeof(Result));
}

static void DrawValues(Test &T, const Format &F, const BYTE *Data)
{
    ID3D11Buffer *Buffer = Values(T, F, Data);

    if (T.Bad())
        return;
    T.Ctx->PSSetConstantBuffers(0, 1, &Buffer);
    T.Draw(3);
}

static void RenderFormats(Test &T, bool Typeless)
{
    T.W = EDGE_X;
    T.H = EDGE_Y;
    Shaders Render(T, RenderPs);

    Cover(T);
    for (UINT i = 0; i < ARRAYSIZE(Formats) && !T.Bad(); ++i)
    {
        const Format &F = Formats[i];

        if ((Typeless && F.Typeless == DXGI_FORMAT_UNKNOWN) || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_RENDER_TARGET))
            continue;
        BYTE *Data = Image(T, F, i * 89 + 5);
        ID3D11Texture2D *Texture = T.Texture(Typeless ? F.Typeless : F.Dxgi, EDGE_X, EDGE_Y, 1, D3D11_BIND_RENDER_TARGET);
        Attach(T, TargetOf(T, Texture, F.Dxgi));
        Render.Use(T, F);
        DrawValues(T, F, Data);
        ExpectCodes(T, F, Data, (const BYTE *)T.ReadTexels(Texture, 0, EDGE_X, EDGE_Y, 1, F.Bytes), TEXELS, 0, "target");
        Blame(T, F.Name);
    }
}

static void Render(Test &T) { RenderFormats(T, false); }
static void RenderCast(Test &T) { RenderFormats(T, true); }

/* The sum of two draws, in linear space for sRGB. One run reports every wrong format. */
static void Blend(Test &T)
{
    D3D11_BLEND_DESC Desc = {};
    ID3D11BlendState *Add = NULL;
    UINT Wrong = 0;

    T.W = EDGE_X;
    T.H = EDGE_Y;
    Shaders Render(T, RenderPs);
    Cover(T);
    Desc.RenderTarget[0].BlendEnable = TRUE;
    Desc.RenderTarget[0].SrcBlend = Desc.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    Desc.RenderTarget[0].SrcBlendAlpha = Desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    Desc.RenderTarget[0].BlendOp = Desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    Desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (T.Bad() || !T.Check(T.Dev->CreateBlendState(&Desc, &Add), "CreateBlendState"))
        return;
    T.Own(Add);
    for (UINT i = 0; i < ARRAYSIZE(Formats) && !T.Bad(); ++i)
    {
        const Format &F = Formats[i];

        if (Integer(F) || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_BLENDABLE))
            continue;
        BYTE *First = Image(T, F, i * 83 + 11, TEXELS, true), *Second = Image(T, F, i * 83 + 47, TEXELS, true);
        BYTE *Sum = (BYTE *)T.Memory(TEXELS * F.Bytes);
        for (UINT t = 0; t < TEXELS; ++t)
            for (UINT c = 0; c < 4; ++c)
            {
                const UINT At = t * F.Bytes;
                const float Total = Decode(F, c, First + At).f + Decode(F, c, Second + At).f;
                const UINT Position = F.Position[c], Bits = F.Bits[c];

                if (!Bits)
                    continue;
                if (F.Kind == FLOAT_)
                    SetBits(Sum + At, Position, Bits, FloatCode(Total, Bits));
                else if (!Linear(F, c))
                    SetBits(Sum + At, Position, Bits, (UINT)(ToSrgb(Total < 1 ? Total : 1) * 255 + 0.5f));
                else
                    SetBits(Sum + At, Position, Bits,
                            GetBits(First + At, Position, Bits) + GetBits(Second + At, Position, Bits));
            }
        ID3D11Texture2D *Texture = T.Texture(F.Dxgi, EDGE_X, EDGE_Y, 1, D3D11_BIND_RENDER_TARGET);
        Attach(T, T.Rtv(Texture));
        Render.Use(T, F);
        if (T.Bad())
            break;
        T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
        DrawValues(T, F, First);
        T.Ctx->OMSetBlendState(Add, NULL, ~0U);
        DrawValues(T, F, Second);
        ExpectCodes(T, F, Sum, (const BYTE *)T.ReadTexels(Texture, 0, EDGE_X, EDGE_Y, 1, F.Bytes), TEXELS, 1, "sum");
        Blame(T, F.Name);
        if (T.Status == 1 && SUCCEEDED(T.Error))
        {
            Print("  %s", T.Message);
            T.Status = 0;
            ++Wrong;
        }
    }
    if (Wrong)
        T.Fail("%u formats wrong, see the lines above", Wrong);
}

/* Point i shows the attribute of vertex i. */
static void VertexFormats(Test &T, const Format *List, UINT Count)
{
    ID3D11Texture2D *Target = BitsTarget(T);
    ID3DBlob *Code[3];
    ID3D11VertexShader *Vs[3];

    for (UINT i = 0; i < 3; ++i)
    {
        char Text[512];

        sprintf(Text, "struct VO { float4 p : SV_Position; nointerpolation uint4 v : VALUE; };\n"
                "VO main(%s v : V, uint i : SV_VertexID) {\n"
                "  VO o; o.p = Center(i %% 8, i / 8); o.v = %s(v); return o; }\n", Types[i], i ? "uint4" : "asuint");
        Code[i] = T.Compile("vs_4_0", Text);
        Vs[i] = T.Vs(Code[i]);
    }
    T.Ps("uint4 main(float4 p : SV_Position, nointerpolation uint4 v : VALUE) : SV_Target { return v; }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    for (UINT i = 0; i < Count && !T.Bad(); ++i)
    {
        const Format &F = List[i];
        const D3D11_INPUT_ELEMENT_DESC Element = {"V", 0, F.Dxgi, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
        const UINT Stride = (F.Bytes + 3) & ~3U, Offset = 0;

        if (!strchr(F.Level100, 'V') || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_IA_VERTEX_BUFFER))
            continue;
        BYTE *Data = Image(T, F, i * 79 + 7), *Vertices = (BYTE *)T.Memory(TEXELS * Stride);
        for (UINT v = 0; v < TEXELS; ++v)
            memcpy(Vertices + v * Stride, Data + v * F.Bytes, F.Bytes);
        ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Vertices, TEXELS * Stride);
        T.Layout(&Element, 1, Code[TypeOf(F)]);
        if (T.Bad())
            break;
        T.Ctx->VSSetShader(Vs[TypeOf(F)], NULL, 0);
        T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Offset);
        T.Draw(TEXELS);
        ExpectValues(T, F, Vertices, Stride, Target, "attribute");
        Blame(T, F.Name);
    }
}

static void Vertex(Test &T)
{
    VertexFormats(T, Formats, ARRAYSIZE(Formats));
    VertexFormats(T, Rgb32, ARRAYSIZE(Rgb32));
}

static void Index(Test &T)
{
    static const UINT List[] = {7, 5, 0, 3, 2};
    USHORT Short[ARRAYSIZE(List)];

    T.Targets(8, 2);
    T.Vs("cbuffer Row : register(b0) { uint row; };\n"
         "GO main(uint i : SV_VertexID) { GO o; o.p = Center(i, row); o.c = Color(i + 1, 0, 0, 255); return o; }\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(List); ++i)
        Short[i] = (USHORT)List[i];
    for (UINT Row = 0; Row < 2; ++Row)
    {
        const UINT Number[4] = {Row, 0, 0, 0};
        ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Number, sizeof(Number));
        ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_INDEX_BUFFER, Row ? (const void *)List : Short,
                                        Row ? sizeof(List) : sizeof(Short));
        if (T.Bad())
            return;
        T.Ctx->VSSetConstantBuffers(0, 1, &Constants);
        /* One index is skipped with the offset of the buffer and one with that of the draw. */
        T.Ctx->IASetIndexBuffer(Buffer, Row ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, Row ? 4 : 2);
        T.Ctx->DrawIndexed(3, 1, 0);
        for (UINT i = 2; i < 5; ++i)
            Expected.At(List[i], Row) = PIXEL(List[i] + 1, 0, 0, 255);
    }
    T.Expect(Expected);
}

static void BufferFormats(Test &T, const Format *List, UINT Count)
{
    ID3D11Texture2D *Target = BitsTarget(T);
    Shaders Load(T, "Buffer<TYPE> b : register(t0);\n"
                    "uint4 main(float4 p : SV_Position) : SV_Target { return BITS(b.Load((uint)p.y * 8 + (uint)p.x)); }\n");

    Cover(T);
    for (UINT i = 0; i < Count && !T.Bad(); ++i)
    {
        const Format &F = List[i];

        if (!strchr(F.Level100, 'F') || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_BUFFER))
            continue;
        BYTE *Data = Image(T, F, i * 73 + 1);
        PsView(T, 0, T.BufferSrv(Data, TEXELS * F.Bytes, F.Dxgi, TEXELS));
        Load.Use(T, F);
        T.Draw(3);
        ExpectValues(T, F, Data, F.Bytes, Target, "typed buffer");
        Blame(T, F.Name);
    }
}

static void Buffers(Test &T)
{
    BufferFormats(T, Formats, ARRAYSIZE(Formats));
    BufferFormats(T, Rgb32, ARRAYSIZE(Rgb32));
}

/* Every 2x2 texels of level 0 have one color, so that level 1 is exact. */
static void GenerateMips(Test &T)
{
    for (UINT i = 0; i < ARRAYSIZE(Formats) && !T.Bad(); ++i)
    {
        const Format &F = Formats[i];

        if (Integer(F) || !(Support(T, F.Dxgi) & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN))
            continue;
        BYTE *Colors = Image(T, F, i * 71 + 9, 4, true), *Data = (BYTE *)T.Memory(16 * F.Bytes);
        for (UINT t = 0; t < 16; ++t)
            memcpy(Data + t * F.Bytes, Colors + (t / 8 * 2 + t % 4 / 2) * F.Bytes, F.Bytes);
        ID3D11Texture2D *Texture = T.Mips(F.Dxgi, 4, 4, 3, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                                          D3D11_RESOURCE_MISC_GENERATE_MIPS);
        ID3D11ShaderResourceView *View = T.Srv(Texture);
        if (!T.Bad())
        {
            T.Ctx->UpdateSubresource(Texture, 0, NULL, Data, 4 * F.Bytes, 0);
            T.Ctx->GenerateMips(View);
        }
        ExpectCodes(T, F, Colors, (const BYTE *)T.ReadTexels(Texture, 1, 2, 2, 1, F.Bytes), 4, 0, "level 1");
        const BYTE *Last = (const BYTE *)T.ReadTexels(Texture, 2, 1, 1, 1, F.Bytes);
        for (UINT c = 0; c < 4 && !T.Bad(); ++c)
        {
            float Want = 0;

            for (UINT t = 0; t < 4; ++t)
                Want += Decode(F, c, Colors + t * F.Bytes).f / 4;
            const float Have = Decode(F, c, Last).f;
            /* One code of the format, or its last bit of a float. */
            const float Limit = F.Kind == FLOAT_ ? 0.035f * (1 + (float)fabs(Want)) : F.Bits[c] ? 1.5f / Mask(F.Bits[c]) : 0;
            if (!(fabs(Have - Want) <= Limit + (Linear(F, c) ? 0 : 0.01f)))
                T.Fail("level 2: channel %u is %g, expected %g", c, Have, Want);
        }
        Blame(T, F.Name);
    }
}

static const struct
{
    DXGI_FORMAT Dxgi, Typeless;
    const char *Name;
    UINT Bytes;
} Blocks[] =
{
#define B(Name, Group, Bytes) {DXGI_FORMAT_##Name, DXGI_FORMAT_##Group##_TYPELESS, #Name, Bytes}
    B(BC1_UNORM, BC1, 8), B(BC1_UNORM_SRGB, BC1, 8), B(BC2_UNORM, BC2, 16), B(BC2_UNORM_SRGB, BC2, 16),
    B(BC3_UNORM, BC3, 16), B(BC3_UNORM_SRGB, BC3, 16), B(BC4_UNORM, BC4, 8), B(BC4_SNORM, BC4, 8),
    B(BC5_UNORM, BC5, 16), B(BC5_SNORM, BC5, 16),
#undef B
};

/* One rectangle of a texture of arbitrary bits goes to another place of a texture of the group. */
static void CopyOne(Test &T, DXGI_FORMAT Dxgi, DXGI_FORMAT Typeless, UINT Bytes, UINT Block)
{
    enum { SIDE = 8 };
    const UINT Row = SIDE * Bytes, Texels = SIDE * Block;
    const D3D11_BOX Box = {Block, 2 * Block, 0, 4 * Block, 7 * Block, 1};
    BYTE *Source = (BYTE *)T.Memory(SIDE * Row), *Want = (BYTE *)T.Memory(SIDE * Row), *Loose = (BYTE *)T.Memory(SIDE * (Row + 32));

    for (UINT i = 0; i < SIDE * Row; ++i)
    {
        Source[i] = (BYTE)Noise(i);
        Want[i] = Loose[i / Row * (Row + 32) + i % Row] = (BYTE)Noise(i + 5000);
    }
    ID3D11Texture2D *From = T.Texture(Dxgi, Texels, Texels, 1, D3D11_BIND_SHADER_RESOURCE, Source, Row);
    ID3D11Texture2D *To = T.Texture(Typeless ? Typeless : Dxgi, Texels, Texels, 1, D3D11_BIND_SHADER_RESOURCE);
    if (T.Bad())
        return;
    T.Ctx->UpdateSubresource(To, 0, NULL, Loose, Row + 32, 0);
    T.Ctx->CopySubresourceRegion(To, 0, 4 * Block, 3 * Block, 0, From, 0, &Box);
    for (UINT y = 0; y < 5; ++y)
        memcpy(Want + (y + 3) * Row + 4 * Bytes, Source + (y + 2) * Row + Bytes, 3 * Bytes);

    /* ReadTexels does not know blocks. */
    const D3D11_TEXTURE2D_DESC Desc = {Texels, Texels, 1, 1, Dxgi, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    ID3D11Texture2D *Staging = NULL;
    if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Staging), "CreateTexture2D (staging)"))
        return;
    T.Own(Staging);
    T.Ctx->CopyResource(Staging, To);
    if (!T.WaitIdle() || !T.Check(T.Ctx->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped), "Map (texture)"))
        return;
    for (UINT i = 0; i < SIDE * Row && !T.Bad(); ++i)
    {
        const BYTE Got = ((const BYTE *)Mapped.pData)[i / Row * Mapped.RowPitch + i % Row];

        if (Got != Want[i])
            T.Fail("row %u byte %u is 0x%02x, expected 0x%02x", i / Row, i % Row, Got, Want[i]);
    }
    T.Ctx->Unmap(Staging, 0);
}

static void Copy(Test &T, bool Compressed)
{
    for (UINT i = 0; i < ARRAYSIZE(Blocks) && Compressed && !T.Bad(); ++i)
    {
        CopyOne(T, Blocks[i].Dxgi, Blocks[i].Typeless, Blocks[i].Bytes, 4);
        Blame(T, Blocks[i].Name);
    }
    for (UINT i = 0; i < ARRAYSIZE(Formats) && !Compressed && !T.Bad(); ++i)
        if (Support(T, Formats[i].Dxgi) & D3D11_FORMAT_SUPPORT_TEXTURE2D)
        {
            CopyOne(T, Formats[i].Dxgi, Formats[i].Typeless, Formats[i].Bytes, 1);
            Blame(T, Formats[i].Name);
        }
}

static void CopyTexels(Test &T) { Copy(T, false); }
static void CopyBlocks(Test &T) { Copy(T, true); }

/* ----------------------------------------------------- block compression -- */

/* Eight-valued channel of BC3 to BC5. */
static float BlockAlpha(const BYTE *Block, UINT Texel, bool Signed)
{
    const UINT Index = GetBits(Block, 16 + Texel * 3, 3);
    const int a = Signed ? (signed char)Block[0] : Block[0], b = Signed ? (signed char)Block[1] : Block[1];
    const float Max = Signed ? 127.0f : 255.0f, x = a < -127 ? -1 : a / Max, y = b < -127 ? -1 : b / Max;

    if (Index < 2)
        return Index ? y : x;
    if (a > b)
        return (x * (8 - Index) + y * (Index - 1)) / 7;
    return Index == 6 ? (Signed ? -1.0f : 0.0f) : Index == 7 ? 1.0f : (x * (6 - Index) + y * (Index - 1)) / 5;
}

static void BlockTexel(DXGI_FORMAT Format, const BYTE *Block, UINT Texel, float *Out)
{
    static const float Third = 1.0f / 3;
    const bool Srgb = Format == DXGI_FORMAT_BC1_UNORM_SRGB || Format == DXGI_FORMAT_BC2_UNORM_SRGB ||
                      Format == DXGI_FORMAT_BC3_UNORM_SRGB;
    const bool Bc1 = Format <= DXGI_FORMAT_BC1_UNORM_SRGB, Bc2 = !Bc1 && Format <= DXGI_FORMAT_BC2_UNORM_SRGB;

    Out[0] = Out[1] = Out[2] = 0;
    Out[3] = 1;
    if (Format >= DXGI_FORMAT_BC4_TYPELESS)
    {
        const bool Signed = Format == DXGI_FORMAT_BC4_SNORM || Format == DXGI_FORMAT_BC5_SNORM;

        Out[0] = BlockAlpha(Block, Texel, Signed);
        if (Format >= DXGI_FORMAT_BC5_TYPELESS)
            Out[1] = BlockAlpha(Block + 8, Texel, Signed);
        return;
    }
    if (Bc2)
        Out[3] = GetBits(Block, Texel * 4, 4) / 15.0f;
    else if (!Bc1)
        Out[3] = BlockAlpha(Block, Texel, false);
    if (!Bc1)
        Block += 8;
    const UINT c0 = GetBits(Block, 0, 16), c1 = GetBits(Block, 16, 16), Index = GetBits(Block, 32 + Texel * 2, 2);
    const bool Four = !Bc1 || c0 > c1;
    if (!Four && Index == 3)
    {
        Out[3] = 0;
        return;
    }
    const float Weight = Index < 2 ? (float)Index : !Four ? 0.5f : Index == 2 ? Third : 2 * Third;
    for (UINT c = 0; c < 3; ++c)
    {
        const UINT Position = c == 0 ? 11 : c == 1 ? 5 : 0, Max = c == 1 ? 63 : 31;
        const float x = (float)(c0 >> Position & Max) / Max, y = (float)(c1 >> Position & Max) / Max;

        Out[c] = x + (y - x) * Weight;
        if (Srgb)
            Out[c] = FromSrgb(Out[c]);
    }
}

static void Compressed(Test &T)
{
    ID3D11Texture2D *Target = BitsTarget(T);

    Cover(T);
    T.Ps("Texture2D t : register(t0);\n"
         "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.Load(int3(p.xy, 0))); }\n");
    /* Even runs view a typeless texture. The two blocks have their endpoints in both orders. */
    for (UINT i = 0; i < 2 * ARRAYSIZE(Blocks) && !T.Bad(); ++i)
    {
        const DXGI_FORMAT Format = Blocks[i / 2].Dxgi;
        const UINT Bytes = Blocks[i / 2].Bytes;
        BYTE Data[32];

        for (UINT b = 0; b < 2 * Bytes; ++b)
            Data[b] = (BYTE)Noise(i / 2 * 64 + b);
        for (UINT b = 0; b < 2; ++b)
            for (UINT Half = 0; Half < Bytes / 8; ++Half)
            {
                BYTE *Ends = Data + b * Bytes + Half * 8;
                const bool Color = Format < DXGI_FORMAT_BC4_TYPELESS && (Half || Bytes == 8);

                /* Swap the ends in place to get the order that this block needs. */
                if (Color)
                {
                    const UINT First = GetBits(Ends, 0, 16), Last = GetBits(Ends, 16, 16);
                    if ((First > Last) != (b == 0))
                    {
                        const BYTE Swap[4] = {Ends[2], Ends[3], Ends[0], Ends[1]};
                        memcpy(Ends, Swap, 4);
                    }
                }
                else if ((Ends[0] > Ends[1]) != (b == 0))
                {
                    const BYTE Swap = Ends[0];
                    Ends[0] = Ends[1];
                    Ends[1] = Swap;
                }
            }
        PsView(T, 0, View2d(T, T.Texture(i % 2 ? Format : Blocks[i / 2].Typeless, EDGE_X, EDGE_Y, 1,
                                         D3D11_BIND_SHADER_RESOURCE, Data, 2 * Bytes), Format));
        T.Draw(3);
        const float *Got = (const float *)T.ReadTexels(Target, 0, EDGE_X, EDGE_Y, 1, 16);
        for (UINT t = 0; t < TEXELS && !T.Bad(); ++t)
        {
            float Want[4];

            BlockTexel(Format, Data + t % 8 / 4 * Bytes, t / 8 * 4 + t % 4, Want);
            for (UINT c = 0; c < 4; ++c)
                /* Hardware may round the values between the ends. */
                if (!(fabs(Got[t * 4 + c] - Want[c]) <= 0.02f))
                    T.Fail("texel %u channel %u is %g, expected %g", t, c, Got[t * 4 + c], Want[c]);
        }
        Blame(T, Blocks[i / 2].Name);
    }
}

/* -------------------------------------------------------- depth-stencil -- */

/* The left half is drawn over a cleared surface; then a shader reads both planes. */
static void Depth(Test &T)
{
    static const struct { DXGI_FORMAT Typeless, Dsv, Depth, Stencil; const char *Name; } List[] =
    {
        {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_UNKNOWN, "D16_UNORM"},
        {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN, "D32_FLOAT"},
        {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
         DXGI_FORMAT_X24_TYPELESS_G8_UINT, "D24_UNORM_S8_UINT"},
        {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
         DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, "D32_FLOAT_S8X24_UINT"},
    };
    ID3D11Texture2D *Target = T.Texture(DXGI_FORMAT_R32G32B32A32_UINT, EDGE_X, EDGE_Y, 1, D3D11_BIND_RENDER_TARGET);
    ID3D11RenderTargetView *TargetView = T.Rtv(Target);
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *Always = NULL;

    T.W = EDGE_X;
    T.H = EDGE_Y;
    Cover(T);
    ID3D11PixelShader *Read = T.Ps("Texture2D d : register(t0); Texture2D<uint4> s : register(t1);\n"
        "uint4 main(float4 p : SV_Position) : SV_Target {\n"
        "  return uint4(asuint(d.Load(int3(p.xy, 0)).x), s.Load(int3(p.xy, 0)).y, 0, 0); }\n");
    Desc.DepthEnable = Desc.StencilEnable = TRUE;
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
    for (UINT i = 0; i < ARRAYSIZE(List) && !T.Bad(); ++i)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC ViewDesc = {};
        ID3D11DepthStencilView *View = NULL;
        ID3D11ShaderResourceView *None[2] = {};
        const bool Stencil = List[i].Stencil != DXGI_FORMAT_UNKNOWN;

        if (!(Support(T, List[i].Dsv) & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL))
        {
            T.Fail("the feature level requires it");
            Blame(T, List[i].Name);
            break;
        }
        ID3D11Texture2D *Texture = T.Texture(List[i].Typeless, EDGE_X, EDGE_Y, 1,
                                             D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
        ViewDesc.Format = List[i].Dsv;
        ViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        if (!T.Bad() && T.Check(T.Dev->CreateDepthStencilView(Texture, &ViewDesc, &View), "CreateDepthStencilView"))
        {
            T.Own(View);
            T.Ctx->PSSetShaderResources(0, 2, None);
            T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH | (Stencil ? D3D11_CLEAR_STENCIL : 0), 0.25f, 0x5a);
            T.Ctx->OMSetRenderTargets(0, NULL, View);
            T.Ctx->OMSetDepthStencilState(Always, 0xc3);
            T.Ctx->PSSetShader(NULL, NULL, 0);
            T.Viewport(0, 0, EDGE_X / 2, EDGE_Y);
            T.Draw(3);
            T.Ctx->OMSetDepthStencilState(NULL, 0);
            T.Ctx->PSSetShader(Read, NULL, 0);
            Attach(T, TargetView);
            PsView(T, 0, View2d(T, Texture, List[i].Depth));
            PsView(T, 1, Stencil ? View2d(T, Texture, List[i].Stencil) : NULL);
            T.Draw(3);
        }
        const Value *Got = (const Value *)T.ReadTexels(Target, 0, EDGE_X, EDGE_Y, 1, 16);
        for (UINT t = 0; t < TEXELS && !T.Bad(); ++t)
        {
            const bool Left = t % EDGE_X < EDGE_X / 2;
            const float Want = Left ? 0.75f : 0.25f;
            const UINT Mark = !Stencil ? 0 : Left ? 0xc3 : 0x5a;

            if (!(fabs(Got[t * 4].f - Want) <= 1e-4f) || Got[t * 4 + 1].u != Mark)
                T.Fail("texel %u has depth %g and stencil 0x%x, expected %g and 0x%x", t, Got[t * 4].f,
                       Got[t * 4 + 1].u, Want, Mark);
        }
        Blame(T, List[i].Name);
    }
}

/* ---------------------------------------------------------- typed UAVs -- */

/* Stores texels of every format, from a dispatch, or from a draw without a target. */
void TypedUavs(Test &T, bool Texture, bool Pixel)
{
    ID3D11ComputeShader *Shaders[6] = {};
    ID3D11PixelShader *PixelShaders[6] = {};

    if (Pixel)
        Cover(T);

    for (UINT i = 0; i < ARRAYSIZE(Formats) && !T.Bad(); ++i)
    {
        static const char *const Names[] = {"unorm float4", "snorm float4", "uint4", "int4", "float4"};
        const Format &F = Formats[i];

        const UINT Need = D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW | (Texture ? 0 : D3D11_FORMAT_SUPPORT_BUFFER);

        /* A8_UNORM is a format for textures alone. */
        if (F.Kind > FLOAT_ || (Support(T, F.Dxgi) & Need) != Need)
            continue;
        if (!Shaders[F.Kind] && !PixelShaders[F.Kind])
        {
            char Text[768];

            sprintf(Text, "cbuffer Values : register(b0) { uint4 v[32]; };\n"
                    "%s<%s> u : register(u0);\n"
                    "%s\n"
                    "  uint n = i.y * 8 + i.x; u[%s] = %s(v[n]); }\n", Texture ? "RWTexture2D" : "RWBuffer", Names[F.Kind],
                    Pixel ? "void main(float4 p : SV_Position) { uint2 i = (uint2)p.xy;" :
                            "[numthreads(8, 4, 1)] void main(uint3 i : SV_DispatchThreadID) {",
                    Texture ? "i.xy" : "n", Integer(F) ? Types[TypeOf(F)] : "asfloat");
            if (Pixel)
                PixelShaders[F.Kind] = T.Ps(Text, "ps_5_0");
            else
                Shaders[F.Kind] = T.Cs(Text);
        }
        BYTE *Data = Image(T, F, i * 67 + 21);
        ID3D11Buffer *Constants = Values(T, F, Data);
        ID3D11Texture2D *Image2d = NULL;
        ID3D11Buffer *Buffer = NULL;
        ID3D11UnorderedAccessView *View;
        if (Texture)
            View = T.Uav(Image2d = T.Texture(F.Dxgi, EDGE_X, EDGE_Y, 1, D3D11_BIND_UNORDERED_ACCESS));
        else
            View = T.BufferUav(Buffer = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, TEXELS * F.Bytes), F.Dxgi, TEXELS);
        if (T.Bad())
        {
            Blame(T, F.Name);
            break;
        }
        if (Pixel)
        {
            T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 0, 1, &View, NULL);
            T.Viewport(0, 0, EDGE_X, EDGE_Y);
            T.Ctx->PSSetShader(PixelShaders[F.Kind], NULL, 0);
            T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
            T.Draw(3);
        }
        else
        {
            T.CsUav(0, View);
            T.Ctx->CSSetShader(Shaders[F.Kind], NULL, 0);
            T.Ctx->CSSetConstantBuffers(0, 1, &Constants);
            T.Dispatch(1);
        }
        ExpectCodes(T, F, Data, Texture ? (const BYTE *)T.ReadTexels(Image2d, 0, EDGE_X, EDGE_Y, 1, F.Bytes) :
                                          (const BYTE *)T.ReadBuffer(Buffer, TEXELS * F.Bytes), TEXELS, 0, "store");
        Blame(T, F.Name);
    }
}

static void UavTextures(Test &T) { TypedUavs(T, true, false); }
static void UavBuffers(Test &T) { TypedUavs(T, false, false); }

/* ------------------------------------------------- GfxTextureFormats -- */

/* A wide texture, whose rows have a padded pitch, and the last slices of an array and a volume. */
static void LoadRgb32(Test &T)
{
    enum { WIDE = 70, SLICES = 3 };
    ID3D11Texture2D *Target;

    LoadFormats(T, Rgb32, ARRAYSIZE(Rgb32), false);
    LoadFormats(T, Rgb32, ARRAYSIZE(Rgb32), true);
    Target = BitsTarget(T);
    Cover(T);
    for (UINT i = 0; i < 2 && !T.Bad(); ++i)
    {
        const Format &F = Rgb32[0];
        const UINT Slice = WIDE * EDGE_Y * F.Bytes;
        BYTE *Data = Image(T, F, 500 + i, WIDE * EDGE_Y * SLICES), Want[TEXELS * 12];
        ID3D11Resource *Texture;

        for (UINT t = 0; t < TEXELS; ++t)
            memcpy(Want + t * F.Bytes, Data + (SLICES - 1) * Slice + (t / EDGE_X * WIDE + WIDE - EDGE_X + t % EDGE_X) * F.Bytes, F.Bytes);
        if (i == 0)
            Texture = T.Texture(F.Dxgi, WIDE, EDGE_Y, SLICES, D3D11_BIND_SHADER_RESOURCE, Data, WIDE * F.Bytes);
        else
        {
            const D3D11_TEXTURE3D_DESC Desc = {WIDE, EDGE_Y, SLICES, 1, F.Dxgi, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
            const D3D11_SUBRESOURCE_DATA Initial = {Data, WIDE * F.Bytes, Slice};
            Texture = T.Texture3d(Desc, &Initial);
        }
        PsView(T, 0, T.Srv(Texture));
        T.Ps(i == 0 ? "Texture2DArray t : register(t0);\n"
                      "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.Load(int4((uint)p.x + 62, p.y, 2, 0))); }\n" :
                      "Texture3D t : register(t0);\n"
                      "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.Load(int4((uint)p.x + 62, p.y, 2, 0))); }\n");
        T.Draw(3);
        ExpectValues(T, F, Want, F.Bytes, Target, i ? "volume" : "array");
        Blame(T, F.Name);
    }
}

/* Two texels in four bytes have a green of their own and share red and blue. */
static void LoadPairs(Test &T)
{
    static const struct { DXGI_FORMAT Dxgi; const char *Name; BYTE Red, Green, Blue; } List[] =
    {
        {DXGI_FORMAT_R8G8_B8G8_UNORM, "R8G8_B8G8_UNORM", 0, 1, 2},
        {DXGI_FORMAT_G8R8_G8B8_UNORM, "G8R8_G8B8_UNORM", 1, 0, 3},
    };
    static const Format Plain = F(R8G8B8A8_UNORM, UNKNOWN, UNORM, 4, 8, 8, 8, 8, 0, 8, 16, 24, "", "");
    ID3D11Texture2D *Target = BitsTarget(T);

    Cover(T);
    T.Ps("Texture2D t : register(t0);\n"
         "uint4 main(float4 p : SV_Position) : SV_Target { return asuint(t.Load(int3(p.xy, 0))); }\n");
    for (UINT i = 0; i < ARRAYSIZE(List) && !T.Bad(); ++i)
    {
        BYTE Data[TEXELS * 2], Want[TEXELS * 4];

        if ((Support(T, List[i].Dxgi) & (D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)) !=
            (D3D11_FORMAT_SUPPORT_SHADER_LOAD | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE))
            T.Fail("the feature level requires it");
        for (UINT b = 0; b < sizeof(Data); ++b)
            Data[b] = (BYTE)Noise(b + i * 100);
        for (UINT t = 0; t < TEXELS; ++t)
        {
            const BYTE *Pair = Data + t / 2 * 4;
            const BYTE Texel[4] = {Pair[List[i].Red], Pair[List[i].Green + t % 2 * 2], Pair[List[i].Blue], 255};
            memcpy(Want + t * 4, Texel, 4);
        }
        PsView(T, 0, T.Srv(T.Texture(List[i].Dxgi, EDGE_X, EDGE_Y, 1, D3D11_BIND_SHADER_RESOURCE, Data, EDGE_X * 2)));
        T.Draw(3);
        ExpectValues(T, Plain, Want, 4, Target, "Load");
        Blame(T, List[i].Name);
    }
}

const Case FormatCases[] =
{
    {"formats_report", 0, Report, "CheckFormatSupport has the uses that feature levels 10_0 and 10_1 require"},
    {"formats_load", 0, Load, "Load from a texture of every format"},
    {"formats_load_cast", 0, LoadCast, "same, from typeless textures"},
    {"formats_sample", 0, Sample, "linear filter between two texels"},
    {"formats_gather", 0, Gather, "Gather of the red channel"},
    {"formats_render", 0, Render, "a draw into every render target format, read back as bits"},
    {"formats_render_cast", 0, RenderCast, "same, typeless textures"},
    {"formats_blend", 0, Blend, "sum of two draws"},
    {"formats_vertex", 0, Vertex, "every vertex format"},
    {"formats_index", 0, Index, "16-bit and 32-bit indices with offsets"},
    {"formats_buffer", 0, Buffers, "Load from a typed buffer of every format"},
    {"formats_generate_mips", 0, GenerateMips, "GenerateMips, two levels read back"},
    {"formats_copy", 0, CopyTexels, "UpdateSubresource and copies of a rectangle into the typeless format"},
    {"formats_copy_bc", 0, CopyBlocks, "same, BC1 to BC5"},
    {"formats_bc", 0, Compressed, "all texels of BC1 to BC5 blocks, typed and typeless textures"},
    {"formats_depth", 0, Depth, "depth and stencil planes read after a clear and a draw"},
    {"formats_rgb32", GATE_TEXTURE_FORMATS, LoadRgb32, "R32G32B32 textures, arrays and volumes"},
    {"formats_pairs", GATE_TEXTURE_FORMATS, LoadPairs, "R8G8_B8G8 and G8R8_G8B8 textures"},
};
const UINT FormatCaseCount = ARRAYSIZE(FormatCases);

const Case FormatUavCases[] =
{
    {"formats_uav_texture", GATE_FL11 | GATE_COMPUTE, UavTextures, "a store into RWTexture2D of every format"},
    {"formats_uav_buffer", GATE_FL11 | GATE_COMPUTE, UavBuffers, "a store into RWBuffer of every format"},
};
const UINT FormatUavCaseCount = ARRAYSIZE(FormatUavCases);
