/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Unordered access views of the output merger
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * All shapes end at pixel edges, so the number of pixel shader runs is exact. No shader
 * has a loop that depends on memory, and every index is bounded by the shader or the view.
 */
#include "test.h"

enum
{
    OM = GATE_FL11 | GATE_PS_UAV,
    OM_MSAA = OM | GATE_MSAA | GATE_MSAA_DEPTH,
    SIDE = 32,
    PIXELS = SIDE * SIDE,
    RAW = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS,
};

/* A list of rectangles between pixel edges, each with a depth of z / 256 and a number. */
struct Rects
{
    UINT Vertices[64 * 6], Count;

    void Add(UINT x, UINT y, UINT w, UINT h, UINT z, UINT n)
    {
        const UINT Common = z << 14 | n << 22;
        const UINT Corners[4] = {x | y << 7, (x + w) | y << 7, x | (y + h) << 7, (x + w) | (y + h) << 7};
        static const UINT Order[6] = {0, 1, 2, 2, 1, 3};

        for (UINT i = 0; i < 6; ++i)
            Vertices[Count++] = Corners[Order[i]] | Common;
    }
};

/* Draws one rectangle as the part of a triangle inside of the scissor. A list that starts
 * with Add(x, y, 2 * w, 2 * h) has that triangle first. Both triangles of a rectangle would
 * run the shader for pixels with several samples on the diagonal, and so would the parts of a
 * clipped triangle. So the targets have twice the size. */
static void DrawPart(Test &T, UINT n, UINT x, UINT y, UINT w, UINT h)
{
    const D3D11_RECT Scissor = {(LONG)x, (LONG)y, (LONG)(x + w), (LONG)(y + h)};

    T.Ctx->RSSetScissorRects(1, &Scissor);
    T.Draw(3, n * 6);
}

#define RECT_VS(In, Number) \
    "struct VO { float4 p : SV_Position; nointerpolation uint n : N; };\n" \
    "VO main(uint id : ID" In ") { VO o; o.p = Corner(id & 127, id >> 7 & 127);\n" \
    "  o.p.z = (id >> 14 & 255) / 256.0; o.n = " Number "; return o; }\n"

static const char RectVs[] = RECT_VS("", "id >> 22");
static const char InstanceVs[] = RECT_VS(", uint i : SV_InstanceID", "(id >> 22) + i * 4");

/* The input of the pixel shaders, and the number of the pixel. */
#define PS_IN \
    "struct PI { float4 p : SV_Position; nointerpolation uint n : N; };\n" \
    "uint At(PI i) { return (uint)i.p.y * 32 + (uint)i.p.x; }\n"

/* Counts its runs per rectangle, and returns the number as a color. */
static const char CountPs[] =
    PS_IN
    "RWByteAddressBuffer Counts : register(u1);\n"
    "float4 main(PI i) : SV_Target { Counts.InterlockedAdd(i.n * 4, 1); return Color(i.n, 1, 2, 3); }\n";

static UINT CountColor(UINT n) { return PIXEL(n, 1, 2, 3); }

static void Shape(Test &T, const Rects &R, const char *Source = RectVs)
{
    ID3DBlob *Code = T.Compile("vs_5_0", Source);

    T.Vs(Code);
    T.Ids(Code, R.Vertices, R.Count);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

static void Bind(Test &T, UINT Targets, ID3D11DepthStencilView *Dsv, UINT First, UINT Count,
                 ID3D11UnorderedAccessView *const *Views)
{
    ID3D11RenderTargetView *Rtvs[8];

    if (T.Bad())
        return;
    for (UINT i = 0; i < Targets; ++i)
        Rtvs[i] = T.TargetView(i);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(Targets, Targets ? Rtvs : NULL, Dsv, First, Count, Views, NULL);
}

static ID3D11Buffer *Zeros(Test &T, UINT Words, UINT Bind = 0, UINT Misc = 0)
{
    return T.Buffer(D3D11_BIND_UNORDERED_ACCESS | Bind, T.Memory(Words * 4), Words * 4, RAW | Misc);
}

static ID3D11UnorderedAccessView *RawView(Test &T, ID3D11Buffer *Buffer, UINT Words)
{
    return T.BufferUav(Buffer, DXGI_FORMAT_R32_TYPELESS, Words, D3D11_BUFFER_UAV_FLAG_RAW);
}

static ID3D11UnorderedAccessView *Part(Test &T, ID3D11Buffer *Buffer, DXGI_FORMAT Format, UINT First, UINT Count,
                                       UINT Flags = 0)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    Desc.Buffer.FirstElement = First;
    Desc.Buffer.NumElements = Count;
    Desc.Buffer.Flags = Flags;
    return T.Uav(Buffer, &Desc);
}

/* As large as the targets. */
static ID3D11DepthStencilView *Depth(Test &T, float Value, UINT Samples = 1)
{
    D3D11_TEXTURE2D_DESC Desc = {T.W, T.H, 1, 1, DXGI_FORMAT_D32_FLOAT, {Samples, 0}, D3D11_USAGE_DEFAULT,
                                 D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *Texture = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Texture), "CreateTexture2D (depth)"))
        return NULL;
    T.Own(Texture);
    ID3D11DepthStencilView *View = T.Dsv(Texture);
    if (!T.Bad())
        T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH, Value, 0);
    return View;
}

static void DepthTest(Test &T, D3D11_COMPARISON_FUNC Func, bool Write)
{
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *State = NULL;

    Desc.DepthEnable = TRUE;
    Desc.DepthWriteMask = Write ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    Desc.DepthFunc = Func;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &State), "CreateDepthStencilState"))
        return;
    T.Own(State);
    T.Ctx->OMSetDepthStencilState(State, 0);
}

/* ------------------------------------------------------- kinds of views -- */

/* The first draw stores through each kind of view, the second one loads all of it and
 * stores a function of it. The views start inside of their buffers. */
static void Types(Test &T)
{
    static const char Store[] =
        PS_IN
        "struct S { uint a; float2 b; int c; };\n"
        "RWByteAddressBuffer Raw : register(u1);\n"
        "RWStructuredBuffer<S> Structs : register(u2);\n"
        "RWBuffer<uint> Uints : register(u3);\n"
        "RWBuffer<int> Ints : register(u4);\n"
        "RWBuffer<float> Floats : register(u5);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i);\n"
        "  Raw.Store2(k * 8, uint2(k + 1, k * 3));\n"
        "  S s; s.a = k ^ 0x55; s.b = float2(k * 0.5, k + 0.25); s.c = -(int)k; Structs[k] = s;\n"
        "  Uints[k] = k * 7; Ints[k] = 5 - (int)k; Floats[k] = k * 0.125;\n"
        "  return Color(1, 2, 3, 4); }\n";
    static const char Load[] =
        PS_IN
        "struct S { uint a; float2 b; int c; };\n"
        "RWByteAddressBuffer Raw : register(u1);\n"
        "RWStructuredBuffer<S> Structs : register(u2);\n"
        "RWBuffer<uint> Uints : register(u3);\n"
        "RWBuffer<int> Ints : register(u4);\n"
        "RWBuffer<float> Floats : register(u5);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), bad = 0;\n"
        "  uint2 r = Raw.Load2(k * 8);\n"
        "  S s = Structs[k];\n"
        "  if (r.x != k + 1 || r.y != k * 3) bad |= 1;\n"
        "  if (s.a != (k ^ 0x55) || s.b.x != k * 0.5 || s.b.y != k + 0.25 || s.c != -(int)k) bad |= 2;\n"
        "  if (Uints[k] != k * 7) bad |= 4;\n"
        "  if (Ints[k] != 5 - (int)k) bad |= 8;\n"
        "  if (Floats[k] != k * 0.125) bad |= 16;\n"
        "  Raw.Store(k * 8 + 4, r.x + r.y); Structs[k].c = s.c - 1;\n"
        "  Uints[k] = r.x; Ints[k] = s.c; Floats[k] = s.b.y;\n"
        "  return Color(bad, 9, 9, 9); }\n";
    enum { BEFORE = 8, AFTER = 8, STRIDE = 4, TOTAL = BEFORE + PIXELS + AFTER };
    const float Half = 0.25f;
    UINT *Expected[5];
    ID3D11Buffer *Buffers[5];
    ID3D11UnorderedAccessView *Views[5];
    Rects R = {};

    for (UINT i = 0; i < 5; ++i)
    {
        const UINT Words = i == 0 ? BEFORE + PIXELS * 2 + AFTER : i == 1 ? TOTAL * STRIDE : TOTAL;
        Expected[i] = (UINT *)T.Memory(Words * 4);
        for (UINT k = 0; k < Words; ++k)
            Expected[i][k] = FILL;
        Buffers[i] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, Words * 4,
                                    i == 0 ? RAW : i == 1 ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0,
                                    i == 1 ? STRIDE * 4 : 0);
    }
    Views[0] = Part(T, Buffers[0], DXGI_FORMAT_R32_TYPELESS, BEFORE, PIXELS * 2, D3D11_BUFFER_UAV_FLAG_RAW);
    /* These shaders do not use the counter of the view. */
    Views[1] = Part(T, Buffers[1], DXGI_FORMAT_UNKNOWN, BEFORE, PIXELS, D3D11_BUFFER_UAV_FLAG_COUNTER);
    Views[2] = Part(T, Buffers[2], DXGI_FORMAT_R32_UINT, BEFORE, PIXELS);
    Views[3] = Part(T, Buffers[3], DXGI_FORMAT_R32_SINT, BEFORE, PIXELS);
    Views[4] = Part(T, Buffers[4], DXGI_FORMAT_R32_FLOAT, BEFORE, PIXELS);
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Store, "ps_5_0");
    Bind(T, 1, NULL, 1, 5, Views);
    T.Draw(6);
    T.Ps(Load, "ps_5_0");
    T.Draw(6);
    for (UINT k = 0; k < PIXELS; ++k)
    {
        const float Values[2] = {k * 0.5f, k + Half};
        UINT *S = Expected[1] + (BEFORE + k) * STRIDE;

        Expected[0][BEFORE + k * 2] = k + 1;
        Expected[0][BEFORE + k * 2 + 1] = k + 1 + k * 3;
        S[0] = k ^ 0x55;
        memcpy(S + 1, Values, sizeof(Values));
        S[3] = 0U - k - 1;
        Expected[2][BEFORE + k] = k + 1;
        Expected[3][BEFORE + k] = 0U - k;
        memcpy(&Expected[4][BEFORE + k], &Values[1], 4);
    }
    T.Expect(T.Image(PIXEL(0, 9, 9, 9)));
    T.ExpectWords("raw", Buffers[0], Expected[0], BEFORE + PIXELS * 2 + AFTER);
    T.ExpectWords("structured", Buffers[1], Expected[1], TOTAL * STRIDE);
    T.ExpectWords("uint", Buffers[2], Expected[2], TOTAL);
    T.ExpectWords("sint", Buffers[3], Expected[3], TOTAL);
    T.ExpectWords("float", Buffers[4], Expected[4], TOTAL);
}

/* Every pixel of four layers takes part. The results do not depend on the order, and each
 * add returns another value, which marks one element. */
static void Atomics(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWByteAddressBuffer Raw : register(u0);\n"
        "RWStructuredBuffer<uint> Structs : register(u1);\n"
        "RWBuffer<uint> Uints : register(u2);\n"
        "RWBuffer<int> Ints : register(u3);\n"
        "RWByteAddressBuffer Marks : register(u4);\n"
        "void main(PI i) {\n"
        "  uint k = At(i) + i.n * 1024, t, old;\n"
        "  Raw.InterlockedAdd(0, 1, t); Marks.InterlockedAdd((t & 4095) * 4, 1);\n"
        "  Raw.InterlockedAdd(4, k); Raw.InterlockedMin(8, k + 5); Raw.InterlockedMax(12, k);\n"
        "  Raw.InterlockedOr(16, 1u << (k & 31)); Raw.InterlockedAnd(20, ~(1u << (k & 15)));\n"
        "  Raw.InterlockedXor(24, k * 0x10001);\n"
        "  Raw.InterlockedCompareExchange(28, 0, 77, old); if (old == 0) Raw.InterlockedAdd(32, 1);\n"
        "  Raw.InterlockedExchange(36, 88, old); if (old == 0) Raw.InterlockedAdd(40, 1);\n"
        "  InterlockedAdd(Structs[1], 1, t); Marks.InterlockedAdd((t & 4095) * 4, 256);\n"
        "  InterlockedMax(Structs[2], k);\n"
        "  InterlockedAdd(Uints[1], 1, t); Marks.InterlockedAdd((t & 4095) * 4, 65536);\n"
        "  InterlockedXor(Uints[2], k * 3);\n"
        "  InterlockedMin(Ints[1], 9 - (int)k); InterlockedMax(Ints[2], (int)k - 5000); }\n";
    enum { LAYERS = 4, RUNS = LAYERS * PIXELS };
    UINT Raw[16] = {}, Structs[4] = {}, Uints[4] = {}, Ints[4] = {};
    UINT *Marks = (UINT *)T.Memory(RUNS * 4);
    ID3D11Buffer *Buffers[5];
    ID3D11UnorderedAccessView *Views[5];
    Rects R = {};

    Raw[2] = Raw[5] = ~0U;
    Ints[2] = 0x80000000U;
    T.Targets(SIDE, SIDE);
    Buffers[0] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Raw, sizeof(Raw), RAW);
    Buffers[1] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Structs, sizeof(Structs),
                          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    Buffers[2] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Uints, sizeof(Uints));
    Buffers[3] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Ints, sizeof(Ints));
    Buffers[4] = Zeros(T, RUNS);
    Views[0] = RawView(T, Buffers[0], 16);
    Views[1] = T.BufferUav(Buffers[1], DXGI_FORMAT_UNKNOWN, 4);
    Views[2] = T.BufferUav(Buffers[2], DXGI_FORMAT_R32_UINT, 4);
    Views[3] = T.BufferUav(Buffers[3], DXGI_FORMAT_R32_SINT, 4);
    Views[4] = RawView(T, Buffers[4], RUNS);
    for (UINT n = 0; n < LAYERS; ++n)
        R.Add(0, 0, SIDE, SIDE, 0, n);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 0, NULL, 0, 5, Views);
    T.Draw(R.Count);
    for (UINT k = 0; k < RUNS; ++k)
    {
        Raw[1] += k;
        Raw[4] |= 1U << (k & 31);
        Raw[5] &= ~(1U << (k & 15));
        Raw[6] ^= k * 0x10001;
        Uints[2] ^= k * 3;
        Marks[k] = 0x10101;
    }
    Raw[0] = Structs[1] = Uints[1] = RUNS;
    Raw[2] = 5;
    Raw[3] = Structs[2] = RUNS - 1;
    Raw[7] = 77;
    Raw[8] = Raw[10] = 1;
    Raw[9] = 88;
    Ints[1] = 9U - (RUNS - 1);
    Ints[2] = RUNS - 1 - 5000U;
    T.ExpectWords("raw", Buffers[0], Raw, 16);
    T.ExpectWords("structured", Buffers[1], Structs, 4);
    T.ExpectWords("uint", Buffers[2], Uints, 4);
    T.ExpectWords("sint", Buffers[3], Ints, 4);
    T.ExpectWords("returned values", Buffers[4], Marks, RUNS);
    T.Expect(T.Image());
}

/* Loads past the end of a view return 0 and stores there do nothing, also if the buffer
 * goes on. The same for a slot without a view. */
static void Bounds(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWByteAddressBuffer Raw : register(u1);\n"
        "RWStructuredBuffer<uint2> Structs : register(u2);\n"
        "RWBuffer<uint> Uints : register(u3);\n"
        "RWByteAddressBuffer NoRaw : register(u4);\n"
        "RWStructuredBuffer<uint2> NoStructs : register(u5);\n"
        "RWBuffer<uint> NoUints : register(u6);\n"
        "RWByteAddressBuffer Runs : register(u7);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i) & 15, bad = 0;\n"
        "  if (Raw.Load(k * 4) != (k < 8 ? 0xfeedface : 0)) bad |= 1;\n"
        "  if (Structs[k].y != (k < 8 ? 0xfeedface : 0)) bad |= 2;\n"
        "  if (Uints[k] != (k < 8 ? 0xfeedface : 0)) bad |= 4;\n"
        "  if (NoRaw.Load(k * 4) != 0) bad |= 8;\n"
        "  if (NoStructs[k].y != 0) bad |= 16;\n"
        "  if (NoUints[k] != 0) bad |= 32;\n"
        "  Raw.Store(k * 4 + 32, k); Structs[k + 8] = k; Uints[k + 8] = k;\n"
        "  NoRaw.Store(k * 4, k); NoStructs[k] = k; NoUints[k] = k;\n"
        "  Runs.InterlockedAdd(0, 1);\n"
        "  return Color(bad, 5, 6, 7); }\n";
    UINT Expected[64], Runs[4] = {PIXELS};
    ID3D11Buffer *Buffers[3], *Counter = Zeros(T, 4);
    ID3D11UnorderedAccessView *Views[7] = {};
    Rects R = {};

    for (UINT i = 0; i < ARRAYSIZE(Expected); ++i)
        Expected[i] = FILL;
    T.Targets(SIDE, SIDE);
    Buffers[0] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 256, RAW);
    Buffers[1] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 256, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8);
    Buffers[2] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 256);
    Views[0] = RawView(T, Buffers[0], 8);
    Views[1] = T.BufferUav(Buffers[1], DXGI_FORMAT_UNKNOWN, 8);
    Views[2] = T.BufferUav(Buffers[2], DXGI_FORMAT_R32_UINT, 8);
    Views[6] = RawView(T, Counter, 4);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 7, Views);
    T.Draw(6);
    T.Expect(T.Image(PIXEL(0, 5, 6, 7)));
    T.ExpectWords("raw", Buffers[0], Expected, 64);
    T.ExpectWords("structured", Buffers[1], Expected, 64);
    T.ExpectWords("uint", Buffers[2], Expected, 64);
    T.ExpectWords("pixels", Counter, Runs, 4);
}

/* ---------------------------------------------------- slots and targets -- */

/* Targets fill the slots up to the first view, and views the rest, together eight. */
static void Slots(Test &T, UINT Targets)
{
    static const char Head[] = PS_IN, Tail[] = "  return o; }\n";
    char *Source = (char *)T.Memory(4096), Line[160];
    ID3D11Buffer *Buffers[8] = {};
    ID3D11UnorderedAccessView *Views[8] = {};
    Rects R = {};

    strcpy(Source, Head);
    for (UINT i = Targets; i < 8; ++i)
    {
        sprintf(Line, "RWByteAddressBuffer B%u : register(u%u);\n", i, i);
        strcat(Source, Line);
        Buffers[i] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, (PIXELS + 4) * 4, RAW);
        Views[i] = RawView(T, Buffers[i], PIXELS);
    }
    if (Targets)
    {
        sprintf(Line, "struct PO { float4 c[%u] : SV_Target; };\nPO main(PI i) { PO o; uint k = At(i);\n", Targets);
        strcat(Source, Line);
    }
    else
        strcat(Source, "void main(PI i) { uint k = At(i);\n");
    for (UINT i = 0; i < 8; ++i)
    {
        sprintf(Line, i < Targets ? "  o.c[%u] = Color(k & 255, k >> 8, %u, 200);\n" :
                                    "  B%u.Store(k * 4, k * 8 + %u);\n", i, i);
        strcat(Source, Line);
    }
    strcat(Source, Targets ? Tail : "}\n");

    T.Targets(SIDE, SIDE, Targets ? Targets : 1);
    R.Add(3, 5, 20, 11, 0, 0);
    R.Add(24, 17, 8, 15, 0, 1);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, Targets, NULL, Targets, 8 - Targets, Views + Targets);
    T.Draw(R.Count);
    for (UINT i = 0; i < 8 && !T.Bad(); ++i)
    {
        Pixels Expected = T.Image();
        UINT *Words = (UINT *)T.Memory((PIXELS + 4) * 4);
        char What[16];

        for (UINT k = 0; k < PIXELS + 4; ++k)
        {
            const UINT x = k % SIDE, y = k / SIDE;
            const bool Drawn = (x >= 3 && x < 23 && y >= 5 && y < 16) || (k < PIXELS && x >= 24 && y >= 17);
            Words[k] = Drawn ? k * 8 + i : FILL;
            if (Drawn)
                Expected.At(x, y) = PIXEL(k & 255, k >> 8, i, 200);
        }
        if (i < Targets)
            T.Expect(Expected, i);
        else
        {
            sprintf(What, "u%u", i);
            T.ExpectWords(What, Buffers[i], Words, PIXELS + 4);
        }
    }
}

static void NoTarget(Test &T) { Slots(T, 0); }
static void OneTarget(Test &T) { Slots(T, 1); }
static void FourTargets(Test &T) { Slots(T, 4); }
static void SevenTargets(Test &T) { Slots(T, 7); }

/* The pixel shader must also run if no target takes its color. */
static void ColorMask(Test &T)
{
    static const char Silent[] =
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "void main(PI i) { Counts.InterlockedAdd(i.n * 4, 1); }\n";
    UINT Counts[8] = {0, 64, 0, 128, 0, 0, 0, 0};
    ID3D11Buffer *Counter = Zeros(T, 8);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    D3D11_BLEND_DESC Desc = {};
    ID3D11BlendState *State = NULL;
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, 8, 8, 0, 1);
    R.Add(8, 8, 16, 8, 0, 3);
    Shape(T, R);
    T.Ps(CountPs, "ps_5_0");
    if (T.Bad() || !T.Check(T.Dev->CreateBlendState(&Desc, &State), "CreateBlendState"))
        return;
    T.Own(State);
    Bind(T, 1, NULL, 1, 1, &View);
    T.Ctx->OMSetBlendState(State, NULL, ~0U);
    T.Draw(6);
    T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
    T.Ps(Silent, "ps_5_0");
    T.Draw(6, 6);
    T.Expect(T.Image());
    T.ExpectWords("pixels", Counter, Counts, 8);
}

/* A target with integers, and one that blends two colors of the shader. */
static void TargetKinds(Test &T)
{
    static const char Integer[] =
        PS_IN
        "RWByteAddressBuffer Counts : register(u2);\n"
        "uint main(PI i) : SV_Target { Counts.InterlockedAdd(0, 1); return At(i) * 0x10001; }\n";
    static const char Dual[] =
        PS_IN
        "RWByteAddressBuffer Counts : register(u2);\n"
        "struct PO { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
        "PO main(PI i) { PO o; Counts.InterlockedAdd(4, 1);\n"
        "  o.a = Color(10, 20, 30, 40); o.b = float4(1, 0, 1, 0); return o; }\n";
    UINT Counts[4] = {PIXELS, 256, 0, 0};
    ID3D11Buffer *Counter = Zeros(T, 4);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 4);
    ID3D11Texture2D *Texture;
    ID3D11RenderTargetView *Target;
    D3D11_BLEND_DESC Desc = {};
    ID3D11BlendState *State = NULL;
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    R.Add(4, 4, 16, 16, 0, 0);
    Shape(T, R);
    Texture = T.Texture(DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1, D3D11_BIND_RENDER_TARGET);
    Target = T.Rtv(Texture);
    T.Ps(Integer, "ps_5_0");
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 2, 1, &View, NULL);
    T.Draw(6);

    Desc.RenderTarget[0].BlendEnable = TRUE;
    Desc.RenderTarget[0].SrcBlend = Desc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    Desc.RenderTarget[0].DestBlend = D3D11_BLEND_SRC1_COLOR;
    Desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_SRC1_ALPHA;
    Desc.RenderTarget[0].BlendOp = Desc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    Desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (!T.Check(T.Dev->CreateBlendState(&Desc, &State), "CreateBlendState"))
        return;
    T.Own(State);
    T.Ps(Dual, "ps_5_0");
    Bind(T, 1, NULL, 2, 1, &View);
    if (T.Bad())
        return;
    T.Ctx->OMSetBlendState(State, NULL, ~0U);
    T.Draw(6, 6);

    Pixels Got = T.ReadTexture(Texture), Expected = T.Image();
    for (UINT k = 0; k < PIXELS && !T.Bad(); ++k)
        if (Got.Data[k] != k * 0x10001)
            T.Fail("integer target, pixel %u: got %08x, expected %08x", k, Got.Data[k], k * 0x10001);
    Expected.Rect(4, 4, 16, 16, PIXEL(64 + 10, 20, 64 + 30, 40));
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 4);
}

/* ---------------------------------------------------- depth and discard -- */

/* Rectangle 0 and 3 pass the depth test, 1 fails, 2 passes in its left half. The shader
 * runs for all pixels, unless it asks for the test first. */
static void DepthOrder(Test &T, bool Early, UINT Samples)
{
    static const char EarlyPs[] =
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "[earlydepthstencil] float4 main(PI i) : SV_Target {\n"
        "  Counts.InterlockedAdd(i.n * 4, 1); return Color(i.n, 1, 2, 3); }\n";
    UINT Counts[8] = {PIXELS / 2, 128, 128, 64, 0, 0, 0, 0};
    const float Clear[4] = {64 / 255.0f, 64 / 255.0f, 64 / 255.0f, 64 / 255.0f};
    ID3D11Buffer *Counter = Zeros(T, 8);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    ID3D11DepthStencilView *Dsv;
    ID3D11Texture2D *Color = NULL;
    ID3D11RenderTargetView *Target;
    UINT Levels = 0;
    Rects R = {};

    T.Targets(2 * SIDE, 2 * SIDE);
    Dsv = Depth(T, 0.75f, Samples);
    static const UINT Areas[4][5] =
    {
        {0, 0, 16, SIDE, 128},
        {0, 0, 16, 8, 160},     /* behind the first one */
        {8, 8, 16, 8, 144},     /* half behind it */
        {0, 16, 8, 8, 64},      /* in front of it */
    };
    for (UINT n = 0; n < 4; ++n)
        R.Add(Areas[n][0], Areas[n][1], Areas[n][2] * 2, Areas[n][3] * 2, Areas[n][4], n);
    Shape(T, R);
    T.Cull(D3D11_CULL_BACK, true);
    DepthTest(T, D3D11_COMPARISON_LESS, true);
    T.Ps(Early ? EarlyPs : CountPs, "ps_5_0");
    if (T.Bad())
        return;
    Target = T.TargetView(0);
    if (Samples > 1)
    {
        D3D11_TEXTURE2D_DESC Desc = {2 * SIDE, 2 * SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {Samples, 0},
                                     D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};

        T.Dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, Samples, &Levels);
        if (!Levels)
            return T.Skip("the driver reports no %ux R8G8B8A8_UNORM", Samples);
        if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Color), "CreateTexture2D (multisampled)"))
            return;
        T.Own(Color);
        Target = T.Rtv(Color);
        if (T.Bad())
            return;
        T.Ctx->ClearRenderTargetView(Target, Clear);
    }
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, Dsv, 1, 1, &View, NULL);
    for (UINT n = 0; n < 4; ++n)
        DrawPart(T, n, Areas[n][0], Areas[n][1], Areas[n][2], Areas[n][3]);
    if (Color)
        T.Ctx->ResolveSubresource(T.Target(0), 0, Color, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    if (Early)
    {
        Counts[1] = 0;
        Counts[2] = 64;
    }
    Pixels Expected = T.Image();
    Expected.Rect(0, 0, 16, SIDE, CountColor(0));
    Expected.Rect(16, 8, 8, 8, CountColor(2));
    Expected.Rect(0, 16, 8, 8, CountColor(3));
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 8);
}

static void LateDepth(Test &T) { DepthOrder(T, false, 1); }
static void EarlyDepth(Test &T) { DepthOrder(T, true, 1); }
static void LateDepthSamples(Test &T) { DepthOrder(T, false, 4); }
static void EarlyDepthSamples(Test &T) { DepthOrder(T, true, 4); }

/* The depth that a draw leaves behind: from the shader, only of kept pixels, or of all
 * pixels if the test came first. A second draw, with EQUAL, makes it visible. */
static void DepthWrites(Test &T)
{
    static const char *const Sources[] =
    {
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "float4 main(PI i, out float z : SV_Depth) : SV_Target {\n"
        "  Counts.InterlockedAdd(0, 1); z = At(i) & 1 ? 0.25 : 0.5; return Color(1, 1, 1, 1); }\n",
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  Counts.InterlockedAdd(4, 1); if (At(i) & 1) discard; Counts.InterlockedAdd(8, 1);\n"
        "  return Color(1, 1, 1, 1); }\n",
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "[earlydepthstencil] float4 main(PI i) : SV_Target {\n"
        "  Counts.InterlockedAdd(12, 1); if (At(i) & 1) discard; Counts.InterlockedAdd(16, 1);\n"
        "  return Color(1, 1, 1, 1); }\n",
    };
    UINT Counts[8] = {256, 256, 128, 256, 128, 0, 0, 0};
    ID3D11Buffer *Counter = Zeros(T, 8);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    ID3D11DepthStencilView *Dsv;
    Rects R = {};

    T.Targets(SIDE, SIDE);
    Dsv = Depth(T, 1.0f);
    for (UINT i = 0; i < 3; ++i)
        R.Add(0, i * 8, SIDE, 8, 128, i);
    R.Add(0, 0, SIDE, SIDE, 128, 9);
    Shape(T, R);
    DepthTest(T, D3D11_COMPARISON_LESS, true);
    Bind(T, 1, Dsv, 1, 1, &View);
    for (UINT i = 0; i < 3; ++i)
    {
        T.Ps(Sources[i], "ps_5_0");
        T.Draw(6, i * 6);
    }
    DepthTest(T, D3D11_COMPARISON_EQUAL, false);
    T.Ps(PS_IN "float4 main(PI i) : SV_Target { return Color(9, 9, 9, 9); }\n", "ps_5_0");
    T.Draw(6, 18);

    Pixels Expected = T.Image();
    for (UINT y = 0; y < 24; ++y)
        for (UINT x = 0; x < SIDE; ++x)
            Expected.At(x, y) = !(x & 1) || y >= 16 ? PIXEL(9, 9, 9, 9) : y < 8 ? PIXEL(1, 1, 1, 1) : CLEAR;
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 8);
}

/* A discarded pixel keeps what it stored before, and stores nothing after. The branch
 * covers whole quads, single pixels and nothing. */
static void Discard(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWByteAddressBuffer Before : register(u1);\n"
        "RWBuffer<uint> After : register(u2);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), x = (uint)i.p.x, y = (uint)i.p.y, old;\n"
        "  Before.Store(k * 4, k);\n"
        "  clip(x < 8 ? -1 : x < 16 ? (int)((x ^ y) & 1) - 1 : 1);\n"
        "  After[k] = k + 1;\n"
        "  if (x >= 16 && (y & 3) == 3) { Before.InterlockedAdd(k * 4, 1000, old); discard;\n"
        "    Before.Store(k * 4, 1); }\n"
        "  return Color(k & 255, k >> 8, 0, 1); }\n";
    UINT *Before = (UINT *)T.Memory(PIXELS * 4), *After = (UINT *)T.Memory(PIXELS * 4);
    ID3D11Buffer *Buffers[2];
    ID3D11UnorderedAccessView *Views[2];
    Rects R = {};

    T.Targets(SIDE, SIDE);
    Buffers[0] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, PIXELS * 4, RAW);
    Buffers[1] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, PIXELS * 4);
    Views[0] = RawView(T, Buffers[0], PIXELS);
    Views[1] = T.BufferUav(Buffers[1], DXGI_FORMAT_R32_UINT, PIXELS);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 2, Views);
    T.Draw(6);
    Pixels Expected = T.Image();
    for (UINT k = 0; k < PIXELS; ++k)
    {
        const UINT x = k % SIDE, y = k / SIDE;
        const bool First = x >= 16 || (x >= 8 && ((x ^ y) & 1)), Second = x >= 16 && (y & 3) == 3;

        Before[k] = Second ? k + 1000 : k;
        After[k] = First ? k + 1 : FILL;
        if (First && !Second)
            Expected.Data[k] = PIXEL(k & 255, k >> 8, 0, 1);
    }
    T.Expect(Expected);
    T.ExpectWords("before", Buffers[0], Before, PIXELS);
    T.ExpectWords("after", Buffers[1], After, PIXELS);
}

/* ---------------------------------------------------------- kinds of draws -- */

/* Rectangle n of instance i counts at n + 4 * i. */
static void DrawCalls(Test &T)
{
    static const UINT Arguments[] = {~0U, 6, 2, 6, 0, 0, ~0U, ~0U};             /* rectangle 1 */
    static const UINT IndexedArguments[] = {12, 3, 6, 12, 0, ~0U, ~0U, ~0U};    /* rectangle 3 and 2 */
    UINT Counts[16] = {}, Indices[18];
    ID3D11Buffer *Counter = Zeros(T, 16), *IndexBuffer, *Indirect, *IndexedIndirect;
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 16);
    Rects R = {};

    T.Targets(SIDE, SIDE);
    for (UINT n = 0; n < 4; ++n)
        R.Add(n * 8, n * 4, 8, 4 + n, 0, n);
    Shape(T, R, InstanceVs);
    T.Ps(CountPs, "ps_5_0");
    for (UINT i = 0; i < 6; ++i)
    {
        Indices[i] = i;             /* with a base of 12: rectangle 2 */
        Indices[6 + i] = 6 + i;     /* with a base of 12: rectangle 3 */
        Indices[12 + i] = i;
    }
    IndexBuffer = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));
    Indirect = T.Buffer(0, Arguments, sizeof(Arguments), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    IndexedIndirect = T.Buffer(0, IndexedArguments, sizeof(IndexedArguments), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    Bind(T, 1, NULL, 1, 1, &View);
    if (T.Bad())
        return;
    T.Ctx->IASetIndexBuffer(IndexBuffer, DXGI_FORMAT_R32_UINT, 0);
    T.Ctx->DrawIndexed(6, 0, 0);
    T.Ctx->DrawInstanced(12, 3, 0, 0);
    T.Ctx->DrawIndexedInstanced(6, 4, 0, 12, 0);
    T.Ctx->DrawInstancedIndirect(Indirect, 4);
    T.Ctx->DrawIndexedInstancedIndirect(IndexedIndirect, 0);
    for (UINT n = 0; n < 4; ++n)
    {
        const UINT Direct = n == 0 || n == 1 ? 3 : n == 2 ? 4 : 0, FromBuffer = n == 0 ? 0 : n == 1 ? 2 : 3;
        for (UINT i = 0; i < 4; ++i)
            Counts[i * 4 + n] = 8 * (4 + n) * ((i < Direct) + (i < FromBuffer) + (n == 0 && i == 0));
    }
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 4; ++n)
    {
        /* The color of the last instance that was drawn. */
        const UINT Last = n == 0 ? 2 : n == 1 ? 1 : 2;
        Expected.Rect(n * 8, n * 4, 8, 4 + n, CountColor(n + Last * 4));
    }
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 16);
}

/* A geometry shader makes the rectangles; with Stream it also writes its vertices. */
static void Geometry(Test &T, bool Stream)
{
    static const char Source[] =
        "struct VO { uint id : ID; };\n"
        "struct GV { float4 p : SV_Position; nointerpolation uint n : N; };\n"
        "[maxvertexcount(4)] void main(point VO v[1], inout TriangleStream<GV> s) {\n"
        "  uint n = v[0].id; GV o; o.n = n;\n"
        "  for (uint i = 0; i < 4; ++i) {\n"
        "    o.p = Corner(n % 4 * 8 + (i & 1) * 6, n / 4 * 8 + (i >> 1) * 5); s.Append(o); } }\n";
    static const UINT Values[] = {0, 1, 2, 3, 4, 5, 6, 7};
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "N", 0, 0, 1, 0}};
    const UINT Stride = 4, Offset = 0;
    UINT Counts[8], Written[8 * 6 + 4];
    ID3D11Buffer *Counter = Zeros(T, 8), *Output = NULL;
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    ID3DBlob *Code = T.Compile("vs_4_0", VsId);

    T.Targets(SIDE, SIDE);
    T.Vs(Code);
    T.Ids(Code, Values, 8);
    if (Stream)
    {
        Output = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, sizeof(Written));
        T.Gs(T.Compile("gs_4_0", Source), Entry, 1, &Stride, 1);
    }
    else
        T.Gs(Source);
    T.Ps(CountPs, "ps_5_0");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    Bind(T, 1, NULL, 1, 1, &View);
    if (T.Bad())
        return;
    if (Stream)
        T.Ctx->SOSetTargets(1, &Output, &Offset);
    T.Draw(5);
    T.Draw(3, 5);
    T.Ctx->SOSetTargets(0, NULL, NULL);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(Written); ++i)
        Written[i] = i < 8 * 6 ? i / 6 : FILL;
    for (UINT n = 0; n < 8; ++n)
    {
        Counts[n] = 30;
        Expected.Rect(n % 4 * 8, n / 4 * 8, 6, 5, CountColor(n));
    }
    if (Stream)
        T.ExpectWords("stream output", Output, Written, ARRAYSIZE(Written));
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 8);
}

static void FromGs(Test &T) { Geometry(T, false); }
static void FromGsWithSo(Test &T) { Geometry(T, true); }

/* The shader runs once per pixel, and once per sample if it asks for the sample. */
static void SampleShading(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWByteAddressBuffer Counts : register(u1);\n"
        "RWBuffer<uint> Samples : register(u2);\n"
        "float4 main(PI i, uint s : SV_SampleIndex) : SV_Target {\n"
        "  Counts.InterlockedAdd(16 + s * 4, 1);\n"
        "  InterlockedOr(Samples[At(i)], 1u << s);\n"
        "  return Color(s * 40, 1, 2, 3); }\n";
    UINT Counts[8] = {0, 128, 0, 0, 128, 128, 128, 128}, Levels = 0;
    UINT *Samples = (UINT *)T.Memory(PIXELS * 4);
    const float Clear[4] = {64 / 255.0f, 64 / 255.0f, 64 / 255.0f, 64 / 255.0f};
    D3D11_TEXTURE2D_DESC Desc = {2 * SIDE, 2 * SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {4, 0},
                                 D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Buffer *Buffers[2] = {Zeros(T, 8), Zeros(T, PIXELS)};
    ID3D11UnorderedAccessView *Views[2] = {RawView(T, Buffers[0], 8),
                                           T.BufferUav(Buffers[1], DXGI_FORMAT_R32_UINT, PIXELS)};
    ID3D11Texture2D *Color = NULL;
    ID3D11RenderTargetView *Target;
    Rects R = {};

    T.Targets(2 * SIDE, 2 * SIDE);
    R.Add(0, 0, 32, 16, 0, 1);
    R.Add(16, 8, 16, 32, 0, 0);
    Shape(T, R);
    T.Cull(D3D11_CULL_BACK, true);
    if (T.Bad())
        return;
    T.Dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &Levels);
    if (!Levels)
        return T.Skip("the driver reports no 4x R8G8B8A8_UNORM");
    if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Color), "CreateTexture2D (multisampled)"))
        return;
    T.Own(Color);
    Target = T.Rtv(Color);
    T.Ps(CountPs, "ps_5_0");
    if (T.Bad())
        return;
    T.Ctx->ClearRenderTargetView(Target, Clear);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 2, Views, NULL);
    DrawPart(T, 0, 0, 0, 16, 8);
    T.Ps(Source, "ps_5_0");
    DrawPart(T, 1, 16, 8, 8, 16);
    if (T.Bad())
        return;
    T.Ctx->ResolveSubresource(T.Target(0), 0, Color, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    Pixels Expected = T.Image();
    Expected.Rect(0, 0, 16, 8, CountColor(1));
    Expected.Rect(16, 8, 8, 16, PIXEL(60, 1, 2, 3));
    for (UINT k = 0; k < PIXELS; ++k)
        Samples[k] = k % SIDE >= 16 && k % SIDE < 24 && k / SIDE >= 8 && k / SIDE < 24 ? 15 : 0;
    T.Expect(Expected);
    T.ExpectWords("runs", Buffers[0], Counts, 8);
    T.ExpectWords("samples", Buffers[1], Samples, PIXELS);
}

/* Constants, textures up to a high slot, a sampler and views in one shader. */
static void Resources(Test &T)
{
    static const char Source[] =
        PS_IN
        "cbuffer C : register(b3) { uint4 k[4]; };\n"
        "Texture2D<float4> Low : register(t0);\n"
        "Texture2D<float4> High : register(t100);\n"
        "Buffer<uint> Numbers : register(t5);\n"
        "SamplerState Point : register(s2);\n"
        "RWByteAddressBuffer Raw : register(u1);\n"
        "RWBuffer<uint> Typed : register(u7);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint n = At(i);\n"
        "  float4 a = Low.SampleLevel(Point, float2(5.5 / 8, 2.5 / 4), 0), b = High.Load(int3(5, 2, 0));\n"
        "  Raw.Store(n * 4, Numbers[n & 7] + k[n & 3].y);\n"
        "  Typed[n] = (uint)(a.g * 255 + 0.5) * 256 + (uint)(b.b * 255 + 0.5);\n"
        "  return float4(a.r, b.g, a.b, b.a); }\n";
    static const UINT Numbers[8] = {3, 1, 4, 1, 5, 9, 2, 6};
    UINT Constants[16] = {}, *Raw = (UINT *)T.Memory(PIXELS * 4), *Typed = (UINT *)T.Memory(PIXELS * 4);
    ID3D11Buffer *Buffers[2], *Constant;
    ID3D11UnorderedAccessView *Views[7] = {};
    ID3D11ShaderResourceView *Srvs[3];
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    Rects R = {};

    for (UINT i = 0; i < 4; ++i)
        Constants[i * 4 + 1] = 100 * (i + 1);
    T.Targets(SIDE, SIDE);
    Buffers[0] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, PIXELS * 4, RAW);
    Buffers[1] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, PIXELS * 4);
    Views[0] = RawView(T, Buffers[0], PIXELS);
    Views[6] = T.BufferUav(Buffers[1], DXGI_FORMAT_R32_UINT, PIXELS);
    Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Constants, sizeof(Constants));
    Srvs[0] = Texel(T, PIXEL(11, 22, 33, 44));
    Srvs[1] = Texel(T, PIXEL(55, 66, 77, 88));
    Srvs[2] = T.BufferSrv(Numbers, sizeof(Numbers), DXGI_FORMAT_R32_UINT, 8);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 7, Views);
    if (T.Bad())
        return;
    T.Ctx->PSSetConstantBuffers(3, 1, &Constant);
    T.Ctx->PSSetSamplers(2, 1, &Sampler);
    T.Ctx->PSSetShaderResources(0, 1, &Srvs[0]);
    T.Ctx->PSSetShaderResources(100, 1, &Srvs[1]);
    T.Ctx->PSSetShaderResources(5, 1, &Srvs[2]);
    T.Draw(6);
    for (UINT k = 0; k < PIXELS; ++k)
    {
        Raw[k] = Numbers[k & 7] + 100 * ((k & 3) + 1);
        Typed[k] = 22 * 256 + 77;
    }
    T.Expect(T.Image(PIXEL(11, 66, 33, 88)));
    T.ExpectWords("raw", Buffers[0], Raw, PIXELS);
    T.ExpectWords("typed", Buffers[1], Typed, PIXELS);
}

/* ------------------------------------------------- queries and predicates -- */

/* Without a target, with a target, and with a failed late depth test. */
static void Queries(Test &T)
{
    static const UINT64 Samples[3] = {64, 96, 0};
    UINT Counts[8] = {0, 64, 96, 32, 0, 0, 0, 0};
    ID3D11Buffer *Counter = Zeros(T, 8);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    ID3D11DepthStencilView *Dsv;
    ID3D11Query *Occlusion[3];
    Rects R = {};

    T.Targets(SIDE, SIDE);
    Dsv = Depth(T, 0.5f);
    R.Add(0, 0, 8, 8, 0, 1);
    R.Add(8, 0, 8, 12, 0, 2);
    R.Add(16, 0, 8, 4, 192, 3);
    Shape(T, R);
    DepthTest(T, D3D11_COMPARISON_LESS, true);
    T.Ps(CountPs, "ps_5_0");
    for (UINT i = 0; i < 3; ++i)
    {
        Occlusion[i] = T.Query(D3D11_QUERY_OCCLUSION);
        Bind(T, i ? 1 : 0, i == 2 ? Dsv : NULL, 1, 1, &View);
        if (T.Bad())
            return;
        T.Ctx->Begin(Occlusion[i]);
        T.Draw(6, i * 6);
        T.Ctx->End(Occlusion[i]);
    }
    for (UINT i = 0; i < 3; ++i)
    {
        UINT64 Got = ~0ULL;
        if (T.Data(Occlusion[i], &Got, sizeof(Got)) && Got != Samples[i])
            T.Fail("draw %u: %I64u samples, expected %I64u", i, Got, Samples[i]);
    }
    Pixels Expected = T.Image();
    Expected.Rect(8, 0, 8, 12, CountColor(2));
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 8);
}

/* A draw that a predicate skips stores nothing. */
static void Predicates(Test &T)
{
    UINT Counts[8] = {0, 64, 64, 0, 64, 0, 0, 0};
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    ID3D11Buffer *Counter = Zeros(T, 8);
    ID3D11UnorderedAccessView *View = RawView(T, Counter, 8);
    ID3D11Predicate *Shown[2] = {};
    Rects R = {};

    T.Targets(SIDE, SIDE);
    for (UINT n = 1; n < 5; ++n)
        R.Add((n - 1) * 8, 0, 8, 8, 0, n);
    Shape(T, R);
    T.Ps(CountPs, "ps_5_0");
    Bind(T, 1, NULL, 1, 1, &View);
    for (UINT i = 0; i < 2 && !T.Bad(); ++i)
    {
        if (!T.Check(T.Dev->CreatePredicate(&Desc, &Shown[i]), "CreatePredicate"))
            return;
        T.Own(Shown[i]);
        T.Ctx->Begin(Shown[i]);
        if (i == 0)
            T.Draw(6);
        T.Ctx->End(Shown[i]);
    }
    if (T.Bad())
        return;
    T.Ctx->SetPredication(Shown[0], FALSE);
    T.Draw(6, 6);
    T.Ctx->SetPredication(Shown[1], FALSE);
    T.Draw(6, 12);
    T.Ctx->SetPredication(NULL, FALSE);
    T.Draw(6, 18);
    Pixels Expected = T.Image();
    for (UINT n = 1; n < 5; ++n)
        if (n != 3)
            Expected.Rect((n - 1) * 8, 0, 8, 8, CountColor(n));
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 8);
}

/* ----------------------------------------------------- order of commands -- */

/* 24 draws, each of which reads what the one before stored in the same places. */
static void DrawToDraw(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWByteAddressBuffer A : register(u1);\n"
        "RWBuffer<uint> B : register(u2);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), v = A.Load(((k * 37 + 11) & 1023) * 4);\n"
        "  uint m = B[(k * 37 + 11) & 1023];\n"
        "  if (i.n & 1) A.Store(k * 4, m + i.n); else B[k] = v * 3 + i.n;\n"
        "  return Color(i.n, 1, 2, 3); }\n";
    UINT *A = (UINT *)T.Memory(PIXELS * 4), *B = (UINT *)T.Memory(PIXELS * 4);
    ID3D11Buffer *Buffers[2];
    ID3D11UnorderedAccessView *Views[2];
    Rects R = {};

    for (UINT k = 0; k < PIXELS; ++k)
        A[k] = k;
    Buffers[0] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, A, PIXELS * 4, RAW);
    Buffers[1] = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, B, PIXELS * 4);
    Views[0] = RawView(T, Buffers[0], PIXELS);
    Views[1] = T.BufferUav(Buffers[1], DXGI_FORMAT_R32_UINT, PIXELS);
    T.Targets(SIDE, SIDE);
    for (UINT n = 0; n < 24; ++n)
        R.Add(0, 0, SIDE, SIDE, 0, n);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 2, Views);
    for (UINT n = 0; n < 24; ++n)
    {
        T.Draw(6, n * 6);
        for (UINT k = 0; k < PIXELS; ++k)
        {
            const UINT From = (k * 37 + 11) & 1023;
            if (n & 1)
                A[k] = B[From] + n;
            else
                B[k] = A[From] * 3 + n;
        }
    }
    T.Expect(T.Image(CountColor(23)));
    T.ExpectWords("A", Buffers[0], A, PIXELS);
    T.ExpectWords("B", Buffers[1], B, PIXELS);
}

/* Pixels store the vertices and the arguments of an indirect draw, and a buffer that this
 * draw reads as a resource. */
static void DrawFromStores(Test &T)
{
    static const char Store[] =
        PS_IN
        "RWByteAddressBuffer Vertices : register(u1);\n"
        "RWByteAddressBuffer Arguments : register(u2);\n"
        "RWByteAddressBuffer Colors : register(u3);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  static const uint2 Corners[6] = {{0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1}};\n"
        "  uint k = At(i), n = k / 6; uint2 c = Corners[k % 6];\n"
        "  if (n < 16) Vertices.Store(k * 4, (n * 2 + c.x * 2) | (16 + c.y * (n + 1)) << 7 | n << 22);\n"
        "  if (k == 0) Arguments.Store4(16, uint4(96, 1, 0, 0));\n"
        "  if (k < 16) Colors.Store(k * 4, k * 5 + 3);\n"
        "  return Color(1, 1, 1, 1); }\n";
    static const char Read[] =
        PS_IN
        "Buffer<uint> Colors : register(t1);\n"
        "RWByteAddressBuffer Counts : register(u1);\n"
        "float4 main(PI i) : SV_Target { Counts.InterlockedAdd(i.n * 4, 1); return Color(Colors[i.n], i.n, 0, 7); }\n";
    UINT Counts[16];
    const UINT Stride = 4, Offset = 0;
    ID3D11Buffer *Buffers[3], *Counter = Zeros(T, 16);
    ID3D11UnorderedAccessView *Views[3], *CounterView = RawView(T, Counter, 16);
    ID3D11ShaderResourceView *Srv;
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};
    Rects R = {};

    T.Targets(SIDE, SIDE);
    Buffers[0] = Zeros(T, 96, D3D11_BIND_VERTEX_BUFFER);
    Buffers[1] = Zeros(T, 8, 0, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    Buffers[2] = Zeros(T, 16, D3D11_BIND_SHADER_RESOURCE);
    for (UINT i = 0; i < 3; ++i)
        Views[i] = RawView(T, Buffers[i], i == 0 ? 96 : i == 1 ? 8 : 16);
    Desc.Format = DXGI_FORMAT_R32_UINT;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    Desc.Buffer.NumElements = 16;
    Srv = T.Srv(Buffers[2], &Desc);
    R.Add(0, 0, SIDE, 4, 0, 0);
    Shape(T, R);
    T.Ps(Store, "ps_5_0");
    Bind(T, 1, NULL, 1, 3, Views);
    T.Draw(6);
    T.Ps(Read, "ps_5_0");
    if (T.Bad())
        return;
    Bind(T, 1, NULL, 1, 1, &CounterView);   /* It also takes the views out of u2 and u3. */
    T.Ctx->IASetVertexBuffers(0, 1, &Buffers[0], &Stride, &Offset);
    T.Ctx->PSSetShaderResources(1, 1, &Srv);
    T.Ctx->DrawInstancedIndirect(Buffers[1], 16);
    Pixels Expected = T.Image();
    Expected.Rect(0, 0, SIDE, 4, PIXEL(1, 1, 1, 1));
    for (UINT n = 0; n < 16; ++n)
    {
        Counts[n] = 2 * (n + 1);
        Expected.Rect(n * 2, 16, 2, n + 1, PIXEL(n * 5 + 3, n, 0, 7));
    }
    T.Expect(Expected);
    T.ExpectWords("pixels", Counter, Counts, 16);
}

/* Clears, dispatches, copies and draws take turns on one buffer. */
static void Turns(Test &T)
{
    static const char Double[] =
        "RWByteAddressBuffer B : register(u0);\n"
        "[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {\n"
        "  B.Store(id.x * 4, B.Load(id.x * 4) * 2 + id.x); }\n";
    static const char Add[] =
        PS_IN
        "RWByteAddressBuffer B : register(u1);\n"
        "float4 main(PI i) : SV_Target { uint old;\n"
        "  B.InterlockedAdd(At(i) * 4, i.n, old); return Color(old & 255, old >> 8 & 255, old >> 16 & 255, i.n); }\n";
    static const UINT Seven[4] = {7, 7, 7, 7}, Nine[4] = {9, 9, 9, 9};
    UINT *Words = (UINT *)T.Memory(PIXELS * 4), *Middle = (UINT *)T.Memory(PIXELS * 4);
    ID3D11Buffer *Buffer = Zeros(T, PIXELS), *Copy = T.FilledBuffer(D3D11_BIND_VERTEX_BUFFER, PIXELS * 4);
    ID3D11UnorderedAccessView *View = RawView(T, Buffer, PIXELS), *None = NULL;
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 5);
    R.Add(0, 0, SIDE, SIDE, 0, 6);
    Shape(T, R);
    T.Cs(Double);
    T.Ps(Add, "ps_5_0");
    if (T.Bad())
        return;
    for (UINT Round = 0; Round < 2; ++Round)
    {
        T.Ctx->ClearUnorderedAccessViewUint(View, Round ? Nine : Seven);
        Bind(T, 1, NULL, 1, 1, &View);
        T.Draw(6);                              /* +5 */
        Bind(T, 1, NULL, 1, 1, &None);
        T.CsUav(0, View);
        T.Dispatch(PIXELS / 64);                /* *2 + k */
        T.CsUav(0, NULL);
        Bind(T, 1, NULL, 1, 1, &View);
        T.Draw(6, 6);                           /* +6 */
        if (Round == 0)
            T.Ctx->CopyResource(Copy, Buffer);
    }
    Pixels Expected = T.Image();
    for (UINT k = 0; k < PIXELS; ++k)
    {
        const UINT Old = 28 + k;
        Middle[k] = 24 + k + 6;
        Words[k] = Old + 6;
        Expected.Data[k] = PIXEL(Old & 255, Old >> 8, 0, 6);
    }
    T.Expect(Expected);
    T.ExpectWords("copy after the first round", Copy, Middle, PIXELS);
    T.ExpectWords("buffer", Buffer, Words, PIXELS);
}

/* Which views stay when the bindings change. */
static void Rebinding(Test &T)
{
    static const UINT Drawn[8] = {0, 64, 64, 0, 64, 0, 0, 0};
    static const UINT Other[8] = {0, 0, 0, 0, 0, 64, 0, 0};
    ID3D11Buffer *Counters[2] = {Zeros(T, 8), Zeros(T, 8)};
    ID3D11UnorderedAccessView *Views[2] = {RawView(T, Counters[0], 8), RawView(T, Counters[1], 8)}, *Got = NULL;
    ID3D11RenderTargetView *Targets[2];
    Rects R = {};

    T.Targets(SIDE, SIDE, 2);
    for (UINT n = 1; n < 6; ++n)
        R.Add((n - 1) * 6, n, 4, 16, 0, n);
    Shape(T, R);
    T.Ps(CountPs, "ps_5_0");
    if (T.Bad())
        return;
    Targets[0] = T.TargetView(1);
    Bind(T, 1, NULL, 1, 1, &Views[0]);
    T.Draw(6);
    /* Another target, the same views. */
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, Targets, NULL, 0, D3D11_KEEP_UNORDERED_ACCESS_VIEWS,
                                                     NULL, NULL);
    T.Draw(6, 6);
    /* This one drops the views, so rectangle 3 counts nowhere. */
    T.Ctx->OMSetRenderTargets(1, Targets, NULL);
    T.Ctx->OMGetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 1, 1, &Got);
    if (Got)
    {
        Got->Release();
        return T.Fail("OMSetRenderTargets kept the view");
    }
    T.Draw(6, 12);
    /* Other views, the same target. */
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL,
                                                     1, 1, &Views[0], NULL);
    T.Draw(6, 18);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL, NULL, NULL,
                                                     1, 1, &Views[1], NULL);
    T.Draw(6, 24);
    for (UINT i = 0; i < 2; ++i)
    {
        Pixels Expected = T.Image();
        for (UINT n = 1; n < 6; ++n)
            if ((n == 1) == (i == 0))
                Expected.Rect((n - 1) * 6, n, 4, 16, CountColor(n));
        T.Expect(Expected, i);
    }
    T.ExpectWords("first view", Counters[0], Drawn, 8);
    T.ExpectWords("second view", Counters[1], Other, 8);
}

/* ------------------------------------------------------------- textures -- */

/* First and Count are the slices of an array or a volume. */
static ID3D11UnorderedAccessView *View(Test &T, ID3D11Resource *Texture, DXGI_FORMAT Format,
                                       D3D11_UAV_DIMENSION Dimension, UINT Mip = 0, UINT First = 0, UINT Count = 0)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = Dimension;
    /* The members of the other dimensions have the same places. */
    Desc.Texture2DArray.MipSlice = Mip;
    Desc.Texture2DArray.FirstArraySlice = First;
    Desc.Texture2DArray.ArraySize = Count;
    return T.Uav(Texture, &Desc);
}

static UINT *Filler(Test &T, UINT Words)
{
    UINT *Result = (UINT *)T.Memory(Words * 4);

    for (UINT i = 0; i < Words; ++i)
        Result[i] = FILL;
    return Result;
}

/* Textures of 32-bit texels in which every texel is FILL. */
static ID3D11Texture1D *Line(Test &T, DXGI_FORMAT Format, UINT Width, UINT Slices)
{
    const D3D11_TEXTURE1D_DESC Desc = {Width, 1, Slices, Format, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const D3D11_SUBRESOURCE_DATA Slice = {Filler(T, Width), Width * 4, Width * 4};
    D3D11_SUBRESOURCE_DATA Initial[8];

    for (UINT i = 0; i < Slices; ++i)
        Initial[i] = Slice;
    return T.Texture1d(Desc, Initial);
}

static ID3D11Texture2D *Image2d(Test &T, DXGI_FORMAT Format, UINT Width, UINT Height, UINT Slices)
{
    return T.Texture(Format, Width, Height, Slices, D3D11_BIND_UNORDERED_ACCESS, Filler(T, Width * Height * Slices), Width * 4);
}

/* Levels of 32-bit texels in which every texel is FILL. */
static ID3D11Texture2D *Levels2d(Test &T, UINT Width, UINT Height, UINT Levels, UINT Slices)
{
    D3D11_SUBRESOURCE_DATA Initial[16];

    for (UINT i = 0; i < Levels * Slices; ++i)
    {
        Initial[i].pSysMem = Filler(T, Width * Height);
        Initial[i].SysMemPitch = Width * 4;
        Initial[i].SysMemSlicePitch = 0;
    }
    return T.Mips(DXGI_FORMAT_R32_UINT, Width, Height, Levels, Slices, D3D11_BIND_UNORDERED_ACCESS, 0, Initial);
}

static ID3D11Texture3D *Volume(Test &T, DXGI_FORMAT Format, UINT Width, UINT Height, UINT Depth, UINT Levels = 1)
{
    const D3D11_TEXTURE3D_DESC Desc = {Width, Height, Depth, Levels, Format, D3D11_USAGE_DEFAULT,
                                       D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const D3D11_SUBRESOURCE_DATA Level = {Filler(T, Width * Height * Depth), Width * 4, Width * Height * 4};
    const D3D11_SUBRESOURCE_DATA Initial[4] = {Level, Level, Level, Level};

    return T.Texture3d(Desc, Initial);
}

/* A draw stores into each texel, and another one replaces it by a function of itself. */
static void Texture(Test &T)
{
    static const char Store[] =
        PS_IN
        "RWTexture2D<uint> Image : register(u1);\n"
        "float4 main(PI i) : SV_Target { uint k = At(i); Image[(uint2)i.p.xy] = k * 3 + 1; return Color(1, 2, 3, 4); }\n";
    static const char Update[] =
        PS_IN
        "RWTexture2D<uint> Image : register(u1);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint v = Image[(uint2)i.p.xy]; Image[(uint2)i.p.xy] = v * 2;\n"
        "  return Color(v & 255, v >> 8, 7, 8); }\n";
    UINT Expected[PIXELS];
    ID3D11Texture2D *Image = Image2d(T, DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1);
    ID3D11UnorderedAccessView *Uav = T.Uav(Image);
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Store, "ps_5_0");
    Bind(T, 1, NULL, 1, 1, &Uav);
    T.Draw(6);
    T.Ps(Update, "ps_5_0");
    T.Draw(6);
    Pixels Color = T.Image();
    for (UINT k = 0; k < PIXELS; ++k)
    {
        const UINT v = k * 3 + 1;
        Expected[k] = v * 2;
        Color.Data[k] = PIXEL(v & 255, v >> 8, 7, 8);
    }
    T.Expect(Color);
    ExpectTexels(T, "Texture2D", Image, 0, SIDE, SIDE, 1, 1, Expected);
}

/* Like Types, with one texture of each dimension. The last one is UNORM, but the shader says
 * float4, as many applications do. */
static void TextureKinds(Test &T)
{
#define KINDS \
    PS_IN \
    "RWTexture1D<int> Line : register(u1);\n" \
    "RWTexture1DArray<float> Lines : register(u2);\n" \
    "RWTexture2D<uint> Image : register(u3);\n" \
    "RWTexture2DArray<uint> Images : register(u4);\n" \
    "RWTexture3D<uint> Volume : register(u5);\n" \
    "RWTexture2D<float4> Colors : register(u6);\n"
    static const char Store[] =
        KINDS
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i); uint2 p = (uint2)i.p.xy;\n"
        "  Line[p.x] = 5 - (int)p.x; Lines[uint2(p.x, p.y & 3)] = p.x * 0.5 + (p.y & 3);\n"
        "  Image[p] = k * 7; Images[uint3(p, 0)] = k + 1; Images[uint3(p, 1)] = k * 5;\n"
        "  Volume[uint3(p, k & 3)] = k + 9; Colors[p] = Color(p.x, p.y, 51, 255);\n"
        "  return Color(1, 2, 3, 4); }\n";
    static const char Load[] =
        KINDS
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), bad = 0; uint2 p = (uint2)i.p.xy;\n"
        "  uint a = Image[p], b = Images[uint3(p, 0)], c = Images[uint3(p, 1)], d = Volume[uint3(p, k & 3)];\n"
        "  if (Line[p.x] != 5 - (int)p.x) bad |= 1;\n"
        "  if (Lines[uint2(p.x, p.y & 3)] != p.x * 0.5 + (p.y & 3)) bad |= 2;\n"
        "  if (a != k * 7) bad |= 4;\n"
        "  if (b != k + 1 || c != k * 5) bad |= 8;\n"
        "  if (d != k + 9 || Volume[uint3(p, (k + 1) & 3)] != 0xfeedface) bad |= 16;\n"
        "  Image[p] = b; Images[uint3(p, 0)] = c; Images[uint3(p, 1)] = d; Volume[uint3(p, k & 3)] = a;\n"
        "  return Color(bad, 9, 9, 9); }\n";
#undef KINDS
    enum { SLICES = 6, LAYERS = 5, DEPTH = 4 };
    UINT Expected[PIXELS], *Texels = Filler(T, PIXELS * DEPTH);
    ID3D11Texture1D *Line1 = Line(T, DXGI_FORMAT_R32_SINT, SIDE, 1);
    ID3D11Texture1D *Lines = Line(T, DXGI_FORMAT_R32_FLOAT, SIDE, SLICES);
    ID3D11Texture2D *Image = Image2d(T, DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1);
    ID3D11Texture2D *Images = Image2d(T, DXGI_FORMAT_R32_UINT, SIDE, SIDE, LAYERS);
    ID3D11Texture3D *Volume3 = Volume(T, DXGI_FORMAT_R32_UINT, SIDE, SIDE, DEPTH);
    ID3D11Texture2D *Colors = Image2d(T, DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1);
    ID3D11UnorderedAccessView *Views[6] =
    {
        T.Uav(Line1), View(T, Lines, DXGI_FORMAT_R32_FLOAT, D3D11_UAV_DIMENSION_TEXTURE1DARRAY, 0, 1, 4), T.Uav(Image),
        View(T, Images, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 0, 2, 2), T.Uav(Volume3), T.Uav(Colors),
    };
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Store, "ps_5_0");
    Bind(T, 1, NULL, 1, 6, Views);
    T.Draw(6);
    T.Ps(Load, "ps_5_0");
    T.Draw(6);
    T.Expect(T.Image(PIXEL(0, 9, 9, 9)));
    for (UINT x = 0; x < SIDE; ++x)
        Expected[x] = 5U - x;
    ExpectTexels(T, "Texture1D", Line1, 0, SIDE, 1, 1, 1, Expected);
    for (UINT s = 0; s < SLICES; ++s)
    {
        for (UINT x = 0; x < SIDE; ++x)
        {
            const float Value = x * 0.5f + (s - 1);
            Expected[x] = FILL;
            if (s >= 1 && s < 5)
                memcpy(&Expected[x], &Value, 4);
        }
        ExpectTexels(T, "Texture1DArray", Lines, s, SIDE, 1, 1, 1, Expected);
    }
    for (UINT k = 0; k < PIXELS; ++k)
    {
        Expected[k] = k + 1;
        Texels[(k & 3) * PIXELS + k] = k * 7;
    }
    ExpectTexels(T, "Texture2D", Image, 0, SIDE, SIDE, 1, 1, Expected);
    ExpectTexels(T, "Texture3D", Volume3, 0, SIDE, SIDE, DEPTH, 1, Texels);
    for (UINT s = 0; s < LAYERS; ++s)
    {
        for (UINT k = 0; k < PIXELS; ++k)
            Expected[k] = s == 2 ? k * 5 : s == 3 ? k + 9 : FILL;
        ExpectTexels(T, "Texture2DArray", Images, s, SIDE, SIDE, 1, 1, Expected);
    }
    for (UINT k = 0; k < PIXELS; ++k)
        Expected[k] = PIXEL(k % SIDE, k / SIDE, 51, 255);
    ExpectTexels(T, "UNORM", Colors, 0, SIDE, SIDE, 1, 1, Expected);
}

/* Each view is one level, of sizes that are no powers of two; what else the resources hold
 * stays. Stores behind the edges of the smaller levels do nothing. */
static void TextureLevels(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWTexture2DArray<uint> L0 : register(u1);\n"
        "RWTexture2DArray<uint> L1 : register(u2);\n"
        "RWTexture2D<uint> L2 : register(u3);\n"
        "RWTexture3D<uint> V1 : register(u4);\n"
        "void main(PI i) {\n"
        "  uint2 p = (uint2)i.p.xy; uint v = p.x | p.y << 8;\n"
        "  L0[uint3(p, 0)] = v | 1 << 16; L1[uint3(p, 0)] = v | 2 << 16; L1[uint3(p, 1)] = v | 3 << 16;\n"
        "  L2[p] = v | 4 << 16;\n"
        "  for (uint z = 0; z < 4; ++z) V1[uint3(p, z)] = v | (5 + z) << 16; }\n";
    enum { WIDTH = 20, HEIGHT = 12, LEVELS = 3, SLICES = 3, DEPTH = 6 };
    ID3D11Texture2D *Array = Levels2d(T, WIDTH, HEIGHT, LEVELS, SLICES);
    ID3D11Texture2D *Single = Levels2d(T, WIDTH, HEIGHT, LEVELS, 1);
    ID3D11Texture3D *Volume3 = Volume(T, DXGI_FORMAT_R32_UINT, WIDTH, HEIGHT, DEPTH, LEVELS);
    ID3D11UnorderedAccessView *Views[4] =
    {
        View(T, Array, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 0, 2, 1),
        View(T, Array, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 1, 0, 2),
        View(T, Single, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2D, 2),
        View(T, Volume3, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE3D, 1, 0, DEPTH / 2),
    };
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 0, NULL, 1, 4, Views);
    T.Draw(6);
    for (UINT m = 0; m < LEVELS; ++m)
    {
        const UINT w = WIDTH >> m, h = HEIGHT >> m, d = DEPTH >> m ? DEPTH >> m : 1;
        UINT *Expected = (UINT *)T.Memory(w * h * d * 4);

        for (UINT s = 0; s < SLICES + 1; ++s)
        {
            const UINT Mark = s == SLICES ? (m == 2 ? 4 : 0) : m == 0 ? (s == 2 ? 1 : 0) : m == 1 && s < 2 ? 2 + s : 0;
            char What[32];

            for (UINT i = 0; i < w * h; ++i)
                Expected[i] = Mark ? i % w | i / w << 8 | Mark << 16 : FILL;
            sprintf(What, "level %u slice %u%s", m, s, s == SLICES ? ", the Texture2D" : "");
            ExpectTexels(T, What, s == SLICES ? Single : Array, s == SLICES ? m : s * LEVELS + m, w, h, 1, 1, Expected);
        }
        for (UINT i = 0; i < w * h * d; ++i)
            Expected[i] = m == 1 ? i % w | i / w % h << 8 | (5 + i / w / h) << 16 : FILL;
        ExpectTexels(T, "Texture3D level", Volume3, m, w, h, d, 1, Expected);
    }
}

/* A view of slices 1 to 3 of six. */
static void VolumeSlices(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWTexture3D<uint> Volume : register(u1);\n"
        "void main(PI i) {\n"
        "  uint3 p = uint3(i.p.xy, 0);\n"
        "  for (; p.z < 4; ++p.z) { uint v = Volume[p]; Volume[p] = v == 0xfeedface ? p.x | p.y << 8 | p.z << 16 : 1; } }\n";
    enum { WIDTH = 20, HEIGHT = 12, DEPTH = 6 };
    UINT *Expected = Filler(T, WIDTH * HEIGHT * DEPTH);
    ID3D11Texture3D *Volume3 = Volume(T, DXGI_FORMAT_R32_UINT, WIDTH, HEIGHT, DEPTH);
    ID3D11UnorderedAccessView *Uav = View(T, Volume3, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE3D, 0, 1, 3);
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, WIDTH, HEIGHT, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 0, NULL, 1, 1, &Uav);
    T.Draw(6);
    for (UINT i = 0; i < WIDTH * HEIGHT * 3; ++i)
        Expected[WIDTH * HEIGHT + i] = i % WIDTH | i / WIDTH % HEIGHT << 8 | i / WIDTH / HEIGHT << 16;
    ExpectTexels(T, "Texture3D", Volume3, 0, WIDTH, HEIGHT, DEPTH, 1, Expected);
}

/* Like Atomics. The constants make the compiler use them as an address. */
static void TextureAtomics(Test &T)
{
    static const char Source[] =
        PS_IN
        "cbuffer C : register(b2) { uint4 At1; uint4 Value; };\n"
        "RWTexture2D<uint> Image : register(u0);\n"
        "RWTexture3D<int> Volume : register(u1);\n"
        "RWTexture1DArray<uint> Lines : register(u2);\n"
        "RWTexture1D<uint> Line : register(u3);\n"
        "RWByteAddressBuffer Marks : register(u4);\n"
        "void main(PI i) {\n"
        "  uint k = At(i) + i.n * 1024, t, old;\n"
        "  InterlockedAdd(Image[uint2(3, 5)], 1, t); Marks.InterlockedAdd((t & 4095) * 4, 1);\n"
        "  InterlockedAdd(Image[At1.xy], Value.x);\n"
        "  InterlockedMin(Image[uint2(7, 0)], k + 5); InterlockedMax(Image[uint2(0, 7)], k);\n"
        "  InterlockedOr(Image[uint2(1, 0)], 1u << (k & 31)); InterlockedAnd(Image[uint2(2, 0)], ~(1u << (k & 15)));\n"
        "  InterlockedXor(Image[uint2(3, 0)], k * 0x10001);\n"
        "  InterlockedCompareExchange(Image[uint2(4, 4)], 0, 77, old); if (old == 0) InterlockedAdd(Line[1], 1);\n"
        "  InterlockedExchange(Image[uint2(5, 4)], 88, old); if (old == 0) InterlockedAdd(Line[2], 1);\n"
        "  InterlockedMin(Volume[uint3(1, 2, 3)], 9 - (int)k); InterlockedMax(Volume[uint3(3, 0, 1)], (int)k - 5000);\n"
        "  InterlockedAdd(Lines[uint2(k & 3, 2)], 1);\n"
        "  InterlockedAdd(Lines[At1.zw], 1, t); Marks.InterlockedAdd((t & 4095) * 4, 256); }\n";
    enum { LAYERS = 4, RUNS = LAYERS * PIXELS, SIZE = 8 };
    static const UINT Constants[8] = {6, 1, 3, 1, 2, 0, 0, 0};
    UINT Image[SIZE * SIZE] = {}, Ints[64] = {}, Slices[4 * 3] = {}, Single[8] = {};
    UINT *Marks = (UINT *)T.Memory(RUNS * 4);
    const D3D11_TEXTURE1D_DESC LineDesc = {8, 1, 1, DXGI_FORMAT_R32_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const D3D11_TEXTURE1D_DESC LinesDesc = {4, 1, 3, DXGI_FORMAT_R32_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const D3D11_TEXTURE3D_DESC VolumeDesc = {4, 4, 4, 1, DXGI_FORMAT_R32_SINT, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    const D3D11_SUBRESOURCE_DATA IntData = {Ints, 16, 64}, SingleData = {Single, 32, 32};
    const D3D11_SUBRESOURCE_DATA SliceData[3] = {{Slices, 16, 16}, {Slices, 16, 16}, {Slices, 16, 16}};
    ID3D11Texture2D *Texture2;
    ID3D11Texture3D *Texture3;
    ID3D11Texture1D *Texture1, *Array1;
    ID3D11Buffer *MarkBuffer = Zeros(T, RUNS), *Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Constants, sizeof(Constants));
    ID3D11UnorderedAccessView *Views[5];
    Rects R = {};

    Image[7] = Image[2] = ~0U;
    Ints[1 * 16 + 3] = 0x80000000U;
    Texture2 = T.Texture(DXGI_FORMAT_R32_UINT, SIZE, SIZE, 1, D3D11_BIND_UNORDERED_ACCESS, Image, SIZE * 4);
    Texture3 = T.Texture3d(VolumeDesc, &IntData);
    Array1 = T.Texture1d(LinesDesc, SliceData);
    Texture1 = T.Texture1d(LineDesc, &SingleData);
    Views[0] = T.Uav(Texture2);
    Views[1] = T.Uav(Texture3);
    Views[2] = T.Uav(Array1);
    Views[3] = T.Uav(Texture1);
    Views[4] = RawView(T, MarkBuffer, RUNS);
    T.Targets(SIDE, SIDE);
    for (UINT n = 0; n < LAYERS; ++n)
        R.Add(0, 0, SIDE, SIDE, 0, n);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 0, NULL, 0, 5, Views);
    if (T.Bad())
        return;
    T.Ctx->PSSetConstantBuffers(2, 1, &Constant);
    T.Draw(R.Count);
    for (UINT k = 0; k < RUNS; ++k)
    {
        Image[1] |= 1U << (k & 31);
        Image[2] &= ~(1U << (k & 15));
        Image[3] ^= k * 0x10001;
        Marks[k] = 0x101;
    }
    Image[5 * SIZE + 3] = RUNS;
    Image[1 * SIZE + 6] = 2 * RUNS;
    Image[7] = 5;
    Image[7 * SIZE] = RUNS - 1;
    Image[4 * SIZE + 4] = 77;
    Image[4 * SIZE + 5] = 88;
    Single[1] = Single[2] = 1;
    Ints[3 * 16 + 2 * 4 + 1] = 9U - (RUNS - 1);
    Ints[1 * 16 + 3] = RUNS - 1 - 5000U;
    Slices[1 * 4 + 3] = RUNS;
    for (UINT i = 0; i < 4; ++i)
        Slices[2 * 4 + i] = RUNS / 4;
    ExpectTexels(T, "Texture2D", Texture2, 0, SIZE, SIZE, 1, 1, Image);
    ExpectTexels(T, "Texture3D", Texture3, 0, 4, 4, 4, 1, Ints);
    ExpectTexels(T, "Texture1D", Texture1, 0, 8, 1, 1, 1, Single);
    for (UINT s = 0; s < 3; ++s)
        ExpectTexels(T, "Texture1DArray", Array1, s, 4, 1, 1, 1, Slices + s * 4);
    T.ExpectWords("returned values", MarkBuffer, Marks, RUNS);
    T.Expect(T.Image());
}

/* Like Bounds: the textures are smaller than the target, and one has slices around the view. */
static void TextureBounds(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWTexture1D<uint> Line : register(u1);\n"
        "RWTexture2D<uint> Image : register(u2);\n"
        "RWTexture2DArray<uint> Images : register(u3);\n"
        "RWTexture3D<uint> Volume : register(u4);\n"
        "RWByteAddressBuffer Runs : register(u5);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint bad = 0; uint2 p = (uint2)i.p.xy; bool In = p.x < 12 && p.y < 10;\n"
        "  if (Line[p.x] != (p.x < 12 ? 0xfeedface : 0)) bad |= 1;\n"
        "  if (Image[p] != (In ? 0xfeedface : 0)) bad |= 2;\n"
        "  if (Images[uint3(p, 1)] != (In ? 0xfeedface : 0)) bad |= 4;\n"
        "  if (Images[uint3(p, 2)] != 0) bad |= 8;\n"
        "  if (Volume[uint3(p, 2)] != (In ? 0xfeedface : 0)) bad |= 16;\n"
        "  if (Volume[uint3(p, 3)] != 0) bad |= 32;\n"
        "  if (Image[uint2(0x80000000 + p.x, p.y)] != 0 || Image[uint2(p.x, ~p.y)] != 0) bad |= 64;\n"
        "  Line[p.x + 12] = 1; Image[p + uint2(12, 0)] = 2; Image[p + uint2(0, 10)] = 3; Image[~p] = 4;\n"
        "  Images[uint3(p + uint2(12, 0), 0)] = 5; Images[uint3(p, 2)] = 6; Images[uint3(p, ~0u)] = 7;\n"
        "  Volume[uint3(p, 3)] = 8; Volume[uint3(p + uint2(0, 10), 0)] = 9;\n"
        "  Runs.InterlockedAdd(0, 1);\n"
        "  return Color(bad, 5, 6, 7); }\n";
    enum { WIDTH = 12, HEIGHT = 10 };
    UINT *Expected = Filler(T, WIDTH * HEIGHT * 3), Runs[4] = {PIXELS};
    ID3D11Texture1D *Line1 = Line(T, DXGI_FORMAT_R32_UINT, WIDTH, 1);
    ID3D11Texture2D *Image = Image2d(T, DXGI_FORMAT_R32_UINT, WIDTH, HEIGHT, 1);
    ID3D11Texture2D *Images = Image2d(T, DXGI_FORMAT_R32_UINT, WIDTH, HEIGHT, 4);
    ID3D11Texture3D *Volume3 = Volume(T, DXGI_FORMAT_R32_UINT, WIDTH, HEIGHT, 3);
    ID3D11Buffer *Counter = Zeros(T, 4);
    ID3D11UnorderedAccessView *Views[5] =
    {
        T.Uav(Line1), T.Uav(Image), View(T, Images, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 0, 1, 2),
        T.Uav(Volume3), RawView(T, Counter, 4),
    };
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 5, Views);
    T.Draw(6);
    T.Expect(T.Image(PIXEL(0, 5, 6, 7)));
    ExpectTexels(T, "Texture1D", Line1, 0, WIDTH, 1, 1, 1, Expected);
    ExpectTexels(T, "Texture2D", Image, 0, WIDTH, HEIGHT, 1, 1, Expected);
    for (UINT s = 0; s < 4; ++s)
        ExpectTexels(T, "Texture2DArray", Images, s, WIDTH, HEIGHT, 1, 1, Expected);
    ExpectTexels(T, "Texture3D", Volume3, 0, WIDTH, HEIGHT, 3, 1, Expected);
    T.ExpectWords("pixels", Counter, Runs, 4);
}

/* Slots without a view return 0, drop stores and have no size. */
static void TextureUnbound(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWTexture1D<uint> Line : register(u1);\n"
        "RWTexture1DArray<float> Lines : register(u2);\n"
        "RWTexture2D<uint> Image : register(u3);\n"
        "RWTexture2DArray<int> Images : register(u4);\n"
        "RWTexture3D<uint> Volume : register(u5);\n"
        "RWTexture2D<unorm float4> Colors : register(u6);\n"
        "RWByteAddressBuffer Runs : register(u7);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), bad = 0; uint2 p = (uint2)i.p.xy; uint3 s, t; uint4 u;\n"
        "  if (Line[p.x] != 0 || Lines[p] != 0) bad |= 1;\n"
        "  if (Image[p] != 0 || Images[uint3(p, 0)] != 0) bad |= 2;\n"
        "  if (Volume[uint3(p, 0)] != 0) bad |= 4;\n"
        "  Line.GetDimensions(s.x); Image.GetDimensions(s.y, s.z); Images.GetDimensions(t.x, t.y, t.z);\n"
        "  Volume.GetDimensions(u.x, u.y, u.z); Lines.GetDimensions(u.w, k);\n"
        "  if (any(s) || any(t) || any(u) || k) bad |= 8;\n"
        "  Line[p.x] = 1; Lines[p] = 1; Image[p] = 1; Images[uint3(p, 0)] = 1; Volume[uint3(p, 0)] = 1; Colors[p] = 1;\n"
        "  Runs.InterlockedAdd(0, 1);\n"
        "  return Color(bad, 5, 6, 7); }\n";
    UINT Runs[4] = {PIXELS};
    ID3D11Buffer *Counter = Zeros(T, 4);
    ID3D11UnorderedAccessView *Views[7] = {};
    Rects R = {};

    Views[6] = RawView(T, Counter, 4);
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 7, Views);
    T.Draw(6);
    T.Expect(T.Image(PIXEL(0, 5, 6, 7)));
    T.ExpectWords("pixels", Counter, Runs, 4);
}

/* GetDimensions of a view of each kind. Every pixel stores the same words. */
static void Dimensions(Test &T)
{
    static const char Textures[] =
        "RWByteAddressBuffer Out : register(u0);\n"
        "RWTexture1D<uint> Line : register(u1);\n"
        "RWTexture1DArray<uint> Lines : register(u2);\n"
        "RWTexture2D<uint> Image : register(u3);\n"
        "RWTexture2DArray<uint> Images : register(u4);\n"
        "RWTexture2DArray<uint> One : register(u5);\n"
        "RWTexture3D<uint> Volume : register(u6);\n"
        "void main() {\n"
        "  uint3 s; float2 f;\n"
        "  Line.GetDimensions(s.x); Out.Store(0, s.x);\n"
        "  Lines.GetDimensions(s.x, s.y); Out.Store2(4, s.xy);\n"
        "  Image.GetDimensions(s.x, s.y); Out.Store2(12, s.xy);\n"
        "  Images.GetDimensions(s.x, s.y, s.z); Out.Store3(20, s);\n"
        "  One.GetDimensions(s.x, s.y, s.z); Out.Store3(32, s);\n"
        "  Volume.GetDimensions(s.x, s.y, s.z); Out.Store3(44, s);\n"
        "  Image.GetDimensions(f.x, f.y); Out.Store2(56, asuint(f)); }\n";
    static const char Buffers[] =
        "RWByteAddressBuffer Out : register(u0);\n"
        "RWByteAddressBuffer Raw : register(u1);\n"
        "struct S { float3 a; };\n"
        "RWStructuredBuffer<S> Structs : register(u2);\n"
        "RWBuffer<uint> Typed : register(u3);\n"
        "RWByteAddressBuffer NoRaw : register(u4);\n"
        "RWStructuredBuffer<S> NoStructs : register(u5);\n"
        "RWBuffer<float> NoTyped : register(u6);\n"
        "void main() {\n"
        "  uint3 s, t; uint n;\n"
        "  Raw.GetDimensions(s.x); Structs.GetDimensions(s.y, n); Typed.GetDimensions(s.z);\n"
        "  NoRaw.GetDimensions(t.x); NoStructs.GetDimensions(t.y, n); NoTyped.GetDimensions(t.z);\n"
        "  Out.Store3(64, s); Out.Store3(76, t); Out.Store(88, n); }\n";
    static const float Size[2] = {10, 6};
    UINT Expected[24] = {31, 17, 3, 10, 6, 10, 6, 2, 9, 5, 1, 12, 6, 3, 0, 0, 40, 5, 11, 0, 0, 0, 12, FILL};
    ID3D11Buffer *Out = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, sizeof(Expected), RAW);
    ID3D11Texture2D *Array = Levels2d(T, 20, 12, 3, 4);
    ID3D11UnorderedAccessView *Views[7] =
    {
        RawView(T, Out, 24), T.Uav(Line(T, DXGI_FORMAT_R32_UINT, 31, 1)),
        View(T, Line(T, DXGI_FORMAT_R32_UINT, 17, 6), DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE1DARRAY, 0, 2, 3),
        View(T, Levels2d(T, 20, 12, 3, 1), DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2D, 1),
        View(T, Array, DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 1, 1, 2),
        View(T, Image2d(T, DXGI_FORMAT_R32_UINT, 9, 5, 1), DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE2DARRAY, 0, 0, 1),
        View(T, Volume(T, DXGI_FORMAT_R32_UINT, 24, 12, 6, 2), DXGI_FORMAT_R32_UINT, D3D11_UAV_DIMENSION_TEXTURE3D, 1, 0, 3),
    };
    Rects R = {};

    memcpy(&Expected[14], Size, sizeof(Size));
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, 8, 8, 0, 0);
    Shape(T, R);
    T.Ps(Textures, "ps_5_0");
    Bind(T, 0, NULL, 0, 7, Views);
    T.Draw(6);
    Views[1] = Part(T, T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 256, RAW), DXGI_FORMAT_R32_TYPELESS, 8, 10,
                    D3D11_BUFFER_UAV_FLAG_RAW);
    Views[2] = Part(T, T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 240, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 12),
                    DXGI_FORMAT_UNKNOWN, 2, 5);
    Views[3] = Part(T, T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, 256), DXGI_FORMAT_R16_UINT, 3, 11);
    Views[4] = Views[5] = Views[6] = NULL;
    T.Ps(Buffers, "ps_5_0");
    Bind(T, 0, NULL, 0, 7, Views);
    T.Draw(6);
    T.ExpectWords("sizes", Out, Expected, 24);
}

static void FormatTextures(Test &T) { TypedUavs(T, true, true); }
static void FormatBuffers(Test &T) { TypedUavs(T, false, true); }

/* One texture is a target, a view of a draw and of a dispatch, and a resource in turn. */
static void TextureTurns(Test &T)
{
    static const char Render[] =
        PS_IN
        "uint main(PI i) : SV_Target { return At(i) * 3 + i.n; }\n";
    static const char Update[] =
        PS_IN
        "RWTexture2D<uint> Image : register(u1);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint v = Image[(uint2)i.p.xy]; Image[(uint2)i.p.xy] = v * 2 + i.n; return Color(v & 255, v >> 8, 1, 1); }\n";
    static const char Add[] =
        "RWTexture2D<uint> Image : register(u0);\n"
        "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { Image[id.xy] = Image[id.xy] + id.x; }\n";
    static const char Read[] =
        PS_IN
        "Texture2D<uint> Image : register(t1);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint v = Image.Load(int3(i.p.xy, 0)); return Color(v & 255, v >> 8 & 255, v >> 16, i.n); }\n";
    static const UINT Seven[4] = {7, 7, 7, 7};
    UINT Values[PIXELS];
    ID3D11Texture2D *Image = T.Texture(DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1, D3D11_BIND_UNORDERED_ACCESS |
                                       D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    ID3D11UnorderedAccessView *Uav = T.Uav(Image), *None = NULL;
    ID3D11ShaderResourceView *Srv = T.Srv(Image), *NoSrv = NULL;
    ID3D11RenderTargetView *Rtv = T.Rtv(Image);
    ID3D11PixelShader *RenderPs = T.Ps(Render, "ps_5_0"), *UpdatePs = T.Ps(Update, "ps_5_0"), *ReadPs = T.Ps(Read, "ps_5_0");
    Rects R = {};

    T.Targets(SIDE, SIDE);
    for (UINT n = 1; n < 4; ++n)
        R.Add(0, 0, SIDE, n == 1 ? SIDE / 2 : SIDE, 0, n);
    Shape(T, R);
    T.Cs(Add);
    if (T.Bad())
        return;
    for (UINT Round = 0; Round < 2; ++Round)
    {
        T.Ctx->ClearUnorderedAccessViewUint(Uav, Seven);
        T.Ctx->OMSetRenderTargets(1, &Rtv, NULL);
        T.Ctx->PSSetShader(RenderPs, NULL, 0);
        T.Draw(6);                              /* the upper half: k * 3 + 1 */
        Bind(T, 1, NULL, 1, 1, &Uav);
        T.Ctx->PSSetShader(UpdatePs, NULL, 0);
        T.Draw(6, 6);                           /* * 2 + 2 */
        T.Draw(6, 12);                          /* * 2 + 3 */
        Bind(T, 1, NULL, 1, 1, &None);
        T.CsUav(0, Uav);
        T.Dispatch(SIDE / 8, SIDE / 8);         /* + x */
        T.CsUav(0, NULL);
        T.Ctx->PSSetShaderResources(1, 1, &Srv);
        T.Ctx->PSSetShader(ReadPs, NULL, 0);
        T.Draw(6, 12);
        T.Ctx->PSSetShaderResources(1, 1, &NoSrv);
    }
    Pixels Expected = T.Image();
    for (UINT k = 0; k < PIXELS; ++k)
    {
        Values[k] = ((k < PIXELS / 2 ? k * 3 + 1 : 7) * 2 + 2) * 2 + 3 + k % SIDE;
        Expected.Data[k] = PIXEL(Values[k] & 255, Values[k] >> 8, 0, 3);
    }
    T.Expect(Expected);
    ExpectTexels(T, "Texture2D", Image, 0, SIDE, SIDE, 1, 1, Values);
}

/* ------------------------------------------------------------- counters -- */

static ID3D11Buffer *Structs(Test &T, UINT Count, UINT Stride, UINT Bind = 0)
{
    return T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS | Bind, Count * Stride, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,
                          Stride);
}

static void ExpectCount(Test &T, const char *What, ID3D11UnorderedAccessView *View, UINT Count)
{
    const UINT Expected[4] = {FILL, Count, FILL, FILL};
    ID3D11Buffer *Copy = T.FilledBuffer(D3D11_BIND_VERTEX_BUFFER, sizeof(Expected));

    if (T.Bad())
        return;
    T.Ctx->CopyStructureCount(Copy, 4, View);
    T.ExpectWords(What, Copy, Expected, ARRAYSIZE(Expected));
}

/* The values, whose order is open, must be First to First + Count - 1. */
static void ExpectOnce(Test &T, const char *What, const UINT *Values, UINT Stride, UINT First, UINT Count)
{
    if (T.Bad())
        return;
    BYTE *Seen = (BYTE *)T.Memory(Count);
    for (UINT i = 0; i < Count; ++i)
    {
        const UINT Value = Values[i * Stride];

        if (Value - First >= Count || Seen[Value - First]++)
            return T.Fail("%s: value %u of %u is %08x, %s", What, i, Count, Value,
                          Value - First >= Count ? "out of range" : "the second time");
    }
}

/* Two draws append behind the three elements that the initial count skips, and a third one
 * consumes the last elements. */
static void AppendConsume(Test &T)
{
    static const char Append[] =
        PS_IN
        "AppendStructuredBuffer<uint2> List : register(u1);\n"
        "float4 main(PI i) : SV_Target { uint k = At(i) + i.n; List.Append(uint2(k, ~k)); return Color(1, 2, 3, 4); }\n";
    static const char Consume[] =
        PS_IN
        "ConsumeStructuredBuffer<uint2> List : register(u1);\n"
        "RWStructuredBuffer<uint2> Out : register(u2);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  Out[((uint)i.p.y & 7) * 8 + ((uint)i.p.x & 7)] = List.Consume(); return Color(5, 6, 7, 8); }\n";
    enum { OLD = 3, FIRST = 512, NEW = FIRST + 128, TAKEN = 64, SPACE = 700 };
    const UINT Start = OLD, Keep[2] = {~0U, ~0U};
    ID3D11Buffer *List = Structs(T, SPACE, 8), *Out = Structs(T, TAKEN, 8);
    ID3D11UnorderedAccessView *Views[2];
    ID3D11RenderTargetView *Target;
    const UINT *Got, *Taken;
    Rects R = {};

    Views[0] = T.BufferUav(List, DXGI_FORMAT_UNKNOWN, SPACE, D3D11_BUFFER_UAV_FLAG_APPEND);
    Views[1] = T.BufferUav(Out, DXGI_FORMAT_UNKNOWN, TAKEN);
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE / 2, 0, 0);              /* k is 0 to 511 */
    R.Add(0, SIDE / 2, SIDE, 4, 0, 0);              /* k is 512 to 639 */
    R.Add(8, 24, 8, 8, 0, 0);
    Shape(T, R);
    T.Ps(Append, "ps_5_0");
    if (T.Bad())
        return;
    Target = T.TargetView(0);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 1, Views, &Start);
    T.Draw(6);
    ExpectCount(T, "count after the first draw", Views[0], OLD + FIRST);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 1, Views, Keep);
    T.Draw(6, 6);
    ExpectCount(T, "count after the second draw", Views[0], OLD + NEW);
    Got = T.ReadBuffer(List, SPACE * 8);
    if (T.Bad())
        return;
    ExpectOnce(T, "appended elements", Got + 2 * OLD, 2, 0, NEW);
    for (UINT i = 0; i < SPACE; ++i)
        if (Got[2 * i + 1] != (i >= OLD && i < OLD + NEW ? ~Got[2 * i] : FILL))
            return T.Fail("element %u: %08x %08x", i, Got[2 * i], Got[2 * i + 1]);

    T.Ps(Consume, "ps_5_0");
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 2, Views, Keep);
    T.Draw(6, 12);
    ExpectCount(T, "count after Consume", Views[0], OLD + NEW - TAKEN);
    Taken = T.ReadBuffer(Out, TAKEN * 8);
    if (T.Bad())
        return;
    for (UINT i = 0; i < TAKEN; ++i)
    {
        const UINT *Element = Got + 2 * (OLD + NEW - TAKEN + i);
        UINT Found = 0;

        for (UINT k = 0; k < TAKEN; ++k)
            Found += Taken[2 * k] == Element[0] && Taken[2 * k + 1] == Element[1];
        if (Found != 1)
            return T.Fail("Consume returned element %u %u times", OLD + NEW - TAKEN + i, Found);
    }
    Pixels Expected = T.Image();
    Expected.Rect(0, 0, SIDE, SIDE / 2 + 4, PIXEL(1, 2, 3, 4));
    Expected.Rect(8, 24, 8, 8, PIXEL(5, 6, 7, 8));
    T.Expect(Expected);
}

/* Two counters in the first and the last slot, both directions, shared with a dispatch, and
 * an initial count for a view that is bound already. */
static void Counters(Test &T)
{
    static const char Head[] =
        PS_IN
        "RWStructuredBuffer<uint> A : register(u0);\n"
        "RWStructuredBuffer<uint> B : register(u7);\n"
        "RWStructuredBuffer<uint2> Out : register(u3);\n"
        "void main(PI i) { uint2 v; v.x = A.IncrementCounter(); v.y = B.%s(); Out[At(i)] = v; }\n";
    static const char Compute[] =
        "RWStructuredBuffer<uint> A : register(u5);\n"
        "[numthreads(64, 1, 1)] void main() { A.IncrementCounter(); }\n";
    enum { FIRST_A = 10, FIRST_B = 1000, THREADS = 64 };
    char Up[sizeof(Head) + 32], Down[sizeof(Head) + 32];
    UINT Counts[8] = {FIRST_A, ~0U, ~0U, ~0U, ~0U, ~0U, ~0U, FIRST_B};
    ID3D11Buffer *Out = Structs(T, PIXELS, 8);
    ID3D11UnorderedAccessView *Views[8] = {};
    ID3D11PixelShader *UpPs, *DownPs;
    Rects R = {};

    Views[0] = T.BufferUav(Structs(T, 4, 4), DXGI_FORMAT_UNKNOWN, 4, D3D11_BUFFER_UAV_FLAG_COUNTER);
    Views[3] = T.BufferUav(Out, DXGI_FORMAT_UNKNOWN, PIXELS);
    Views[7] = T.BufferUav(Structs(T, 4, 4), DXGI_FORMAT_UNKNOWN, 4, D3D11_BUFFER_UAV_FLAG_COUNTER);
    sprintf(Up, Head, "IncrementCounter");
    sprintf(Down, Head, "DecrementCounter");
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 0);
    Shape(T, R);
    DownPs = T.Ps(Down, "ps_5_0");
    UpPs = T.Ps(Up, "ps_5_0");
    T.Cs(Compute);
    if (T.Bad())
        return;
    T.Ctx->PSSetShader(UpPs, NULL, 0);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 0, 8, Views, Counts);
    T.Draw(6);
    const UINT *Got = T.ReadBuffer(Out, PIXELS * 8);
    ExpectOnce(T, "IncrementCounter of u0", Got, 2, FIRST_A, PIXELS);
    ExpectOnce(T, "IncrementCounter of u7", Got + 1, 2, FIRST_B, PIXELS);
    ExpectCount(T, "u0 after the first draw", Views[0], FIRST_A + PIXELS);
    ExpectCount(T, "u7 after the first draw", Views[7], FIRST_B + PIXELS);
    if (T.Bad())
        return;

    T.Ctx->PSSetShader(DownPs, NULL, 0);
    T.Draw(6);
    Got = T.ReadBuffer(Out, PIXELS * 8);
    ExpectOnce(T, "second IncrementCounter of u0", Got, 2, FIRST_A + PIXELS, PIXELS);
    ExpectOnce(T, "DecrementCounter of u7", Got + 1, 2, FIRST_B, PIXELS);
    ExpectCount(T, "u0 after the second draw", Views[0], FIRST_A + 2 * PIXELS);
    ExpectCount(T, "u7 after the second draw", Views[7], FIRST_B);
    if (T.Bad())
        return;

    T.CsUav(5, Views[0]);
    T.Dispatch(1);
    T.CsUav(5, NULL);
    Counts[0] = ~0U;
    Counts[7] = 5;
    T.Ctx->PSSetShader(UpPs, NULL, 0);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(0, NULL, NULL, 0, 8, Views, Counts);
    T.Draw(6);
    Got = T.ReadBuffer(Out, PIXELS * 8);
    ExpectOnce(T, "IncrementCounter of u0 after a dispatch", Got, 2, FIRST_A + 2 * PIXELS + THREADS, PIXELS);
    ExpectOnce(T, "IncrementCounter of u7 with a new count", Got + 1, 2, 5, PIXELS);
    ExpectCount(T, "u0 at the end", Views[0], FIRST_A + 3 * PIXELS + THREADS);
    ExpectCount(T, "u7 at the end", Views[7], 5 + PIXELS);
    T.Expect(T.Image());
}

/* Each appended element becomes an instance of the next draw, whose arguments get the count. */
static void AppendedInstances(Test &T)
{
    static const char Append[] =
        PS_IN
        "AppendStructuredBuffer<uint> List : register(u1);\n"
        "float4 main(PI i) : SV_Target { if (((uint)i.p.x & 3) == 1) List.Append(1023 - At(i)); return Color(1, 2, 3, 4); }\n";
    static const char Draw[] =
        "StructuredBuffer<uint> List : register(t0);\n"
        "struct VO { float4 p : SV_Position; nointerpolation uint n : N; };\n"
        "VO main(uint id : ID, uint i : SV_InstanceID) {\n"
        "  uint k = List[i]; VO o; o.n = k & 255;\n"
        "  o.p = Corner((k & 31) + (id & 1), (k >> 5) + (id >> 7 & 1)); return o; }\n";
    static const UINT Arguments[8] = {6, 0, 6, 0, ~0U, ~0U, ~0U, ~0U};
    const UINT Zero = 0;
    ID3D11Buffer *List = Structs(T, PIXELS, 4, D3D11_BIND_SHADER_RESOURCE);
    ID3D11Buffer *Indirect = T.Buffer(0, Arguments, sizeof(Arguments), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    ID3D11UnorderedAccessView *View = T.BufferUav(List, DXGI_FORMAT_UNKNOWN, PIXELS, D3D11_BUFFER_UAV_FLAG_APPEND);
    ID3D11ShaderResourceView *Srv = T.Srv(List);
    ID3D11RenderTargetView *Target;
    Rects R = {};

    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, 8, 0, 0);
    R.Add(0, 0, 1, 1, 0, 0);
    Shape(T, R);
    T.Ps(Append, "ps_5_0");
    if (T.Bad())
        return;
    Target = T.TargetView(0);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 1, &View, &Zero);
    T.Draw(6);
    T.Ctx->CopyStructureCount(Indirect, 4, View);
    T.Ctx->OMSetRenderTargets(1, &Target, NULL);
    ID3DBlob *Code = T.Compile("vs_5_0", Draw);
    T.Vs(Code);
    T.Ps(PS_IN "float4 main(PI i) : SV_Target { return Color(i.n, 5, 6, 7); }\n", "ps_5_0");
    if (T.Bad())
        return;
    T.Ctx->VSSetShaderResources(0, 1, &Srv);
    T.Ctx->DrawInstancedIndirect(Indirect, 0);
    Pixels Expected = T.Image();
    Expected.Rect(0, 0, SIDE, 8, PIXEL(1, 2, 3, 4));
    for (UINT k = 0; k < SIDE * 8; ++k)
        if ((k & 3) == 1)
            Expected.Data[1023 - k] = PIXEL((1023 - k) & 255, 5, 6, 7);
    T.Expect(Expected);
    ExpectCount(T, "count", View, SIDE * 8 / 4);
}

/* -------------------------------------------------------- helper pixels -- */

/* Derivatives and Sample need whole quads. The pixels that only complete a quad, at odd edges,
 * on diagonals and after a discard, must not store, count or append. */
static void Helpers(Test &T)
{
    static const char Source[] =
        PS_IN
        "Texture2D<float4> Image : register(t0); SamplerState Nearest : register(s0);\n"
        "RWByteAddressBuffer Counts : register(u1);\n"
        "RWStructuredBuffer<uint> Marks : register(u2);\n"
        "RWTexture2D<uint> Runs : register(u3);\n"
        "RWBuffer<uint> Olds : register(u4);\n"
        "AppendStructuredBuffer<uint> List : register(u5);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint k = At(i), old;\n"
        "  Counts.InterlockedAdd(0, 1, old); InterlockedAdd(Olds[old & 1023], 1);\n"
        "  Counts.InterlockedAdd(8 + i.n * 4, 1);\n"
        "  InterlockedAdd(Marks[Marks.IncrementCounter() & 1023], 1);\n"
        "  InterlockedAdd(Runs[(uint2)i.p.xy], 1);\n"
        "  List.Append(k);\n"
        "  float2 d = float2(ddx(i.p.x * 3), ddy(i.p.y * 5));\n"
        "  clip(k % 3 == 1 ? -1 : 1);\n"
        "  Counts.InterlockedAdd(4, 1);\n"
        "  float e = ddx(i.p.x * 7) + ddy(i.p.y * 4), t = Image.Sample(Nearest, i.p.xy / 32).x;\n"
        "  return float4(d, e, t * 255) / 255; }\n";
    static const UINT Areas[][4] =
    {
        {1, 1, 7, 5}, {9, 2, 1, 9}, {13, 3, 1, 1}, {17, 5, 13, 11}, {3, 15, 9, 13}, {20, 20, 5, 5}, {30, 1, 1, 30},
    };
    const UINT Start[5] = {~0U, 0, ~0U, ~0U, 0};
    UINT *Marks = Filler(T, PIXELS), *Runs = (UINT *)T.Memory(PIXELS * 4), *Olds = (UINT *)T.Memory(PIXELS * 4);
    UINT Counts[16] = {}, Total = 0, *Texels[3];
    D3D11_SUBRESOURCE_DATA Initial[3];
    ID3D11Buffer *Buffers[4];
    ID3D11Texture2D *Image, *RunImage;
    ID3D11UnorderedAccessView *Views[5];
    ID3D11ShaderResourceView *Srv;
    ID3D11SamplerState *Nearest = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    ID3D11RenderTargetView *Target;
    Rects R = {};

    /* Two texels per pixel ask for the second level, which has its own color. */
    for (UINT i = 0; i < 3; ++i)
    {
        const UINT Size = 64 >> i;

        Texels[i] = (UINT *)T.Memory(Size * Size * 4);
        for (UINT k = 0; k < Size * Size; ++k)
            Texels[i][k] = PIXEL(50 + 50 * i, 0, 0, 0);
        Initial[i].pSysMem = Texels[i];
        Initial[i].SysMemPitch = Size * 4;
        Initial[i].SysMemSlicePitch = 0;
    }
    Image = T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, 64, 64, 3, 1, D3D11_BIND_SHADER_RESOURCE, 0, Initial);
    Srv = T.Srv(Image);
    RunImage = T.Texture(DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1, D3D11_BIND_UNORDERED_ACCESS, T.Memory(PIXELS * 4),
                         SIDE * 4);
    Buffers[0] = Zeros(T, 16);
    Buffers[1] = Structs(T, PIXELS, 4);
    Buffers[2] = Zeros(T, PIXELS);
    Buffers[3] = Structs(T, PIXELS, 4);
    Views[0] = RawView(T, Buffers[0], 16);
    Views[1] = T.BufferUav(Buffers[1], DXGI_FORMAT_UNKNOWN, PIXELS, D3D11_BUFFER_UAV_FLAG_COUNTER);
    Views[2] = T.Uav(RunImage);
    Views[3] = T.BufferUav(Buffers[2], DXGI_FORMAT_R32_UINT, PIXELS);
    Views[4] = T.BufferUav(Buffers[3], DXGI_FORMAT_UNKNOWN, PIXELS, D3D11_BUFFER_UAV_FLAG_APPEND);
    T.Targets(SIDE, SIDE);
    for (UINT n = 0; n < ARRAYSIZE(Areas); ++n)
        R.Add(Areas[n][0], Areas[n][1], Areas[n][2], Areas[n][3], 0, n);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    if (T.Bad())
        return;
    Target = T.TargetView(0);
    T.Ctx->PSSetShaderResources(0, 1, &Srv);
    T.Ctx->PSSetSamplers(0, 1, &Nearest);
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 5, Views, Start);
    T.Draw(R.Count);

    Pixels Expected = T.Image();
    for (UINT n = 0; n < ARRAYSIZE(Areas); ++n)
        for (UINT y = Areas[n][1]; y < Areas[n][1] + Areas[n][3]; ++y)
            for (UINT x = Areas[n][0]; x < Areas[n][0] + Areas[n][2]; ++x)
            {
                const UINT k = y * SIDE + x;

                Runs[k] = 1;
                Olds[Total] = 1;
                Marks[Total++] = FILL + 1;
                ++Counts[2 + n];
                if (k % 3 == 1)
                    continue;
                ++Counts[1];
                Expected.Data[k] = PIXEL(3, 5, 11, 100);
            }
    Counts[0] = Total;
    T.Expect(Expected);
    T.ExpectWords("pixels", Buffers[0], Counts, 16);
    ExpectTexels(T, "runs", RunImage, 0, SIDE, SIDE, 1, 1, Runs);
    T.ExpectWords("returned values", Buffers[2], Olds, PIXELS);
    T.ExpectWords("returned counts", Buffers[1], Marks, PIXELS);
    ExpectCount(T, "counter", Views[1], Total);
    ExpectCount(T, "appended", Views[4], Total);
    const UINT *List = T.ReadBuffer(Buffers[3], PIXELS * 4);
    for (UINT i = 0; i < PIXELS && !T.Bad(); ++i)
        if (i >= Total ? List[i] != FILL : List[i] >= PIXELS || !Runs[List[i]]--)
            T.Fail("appended element %u is %08x", i, List[i]);
}

/* Clears between draws, while the views stay bound. */
static void TextureClears(Test &T)
{
    static const char Source[] =
        PS_IN
        "RWTexture2D<uint> Numbers : register(u1);\n"
        "RWTexture2DArray<unorm float4> Colors : register(u2);\n"
        "float4 main(PI i) : SV_Target {\n"
        "  uint2 p = (uint2)i.p.xy; InterlockedAdd(Numbers[p], 100 * i.n);\n"
        "  Colors[uint3(p, 0)] = Color(p.x, p.y, i.n, 9); return Color(1, 2, 3, i.n); }\n";
    static const UINT Seven[4] = {7, 7, 7, 7};
    static const float Fifths[4] = {0.2f, 0.4f, 0.6f, 0.8f};
    UINT *Numbers = (UINT *)T.Memory(PIXELS * 4), *Colors = (UINT *)T.Memory(PIXELS * 4), *Rest = Filler(T, PIXELS);
    ID3D11Texture2D *NumberImage = Image2d(T, DXGI_FORMAT_R32_UINT, SIDE, SIDE, 1);
    ID3D11Texture2D *ColorImage = Image2d(T, DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 2);
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};
    ID3D11UnorderedAccessView *Views[2];
    Rects R = {};

    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2DARRAY;
    Desc.Texture2DArray.FirstArraySlice = 1;
    Desc.Texture2DArray.ArraySize = 1;
    Views[0] = T.Uav(NumberImage);
    Views[1] = T.Uav(ColorImage, &Desc);
    T.Targets(SIDE, SIDE);
    R.Add(0, 0, SIDE, SIDE, 0, 1);
    R.Add(5, 3, 17, 9, 0, 2);
    R.Add(9, 6, 17, 20, 0, 3);
    Shape(T, R);
    T.Ps(Source, "ps_5_0");
    Bind(T, 1, NULL, 1, 2, Views);
    if (T.Bad())
        return;
    T.Draw(6);
    T.Ctx->ClearUnorderedAccessViewUint(Views[0], Seven);
    T.Draw(6, 6);
    T.Ctx->ClearUnorderedAccessViewFloat(Views[1], Fifths);
    T.Draw(6, 12);
    Pixels Expected = T.Image(PIXEL(1, 2, 3, 1));
    Expected.Rect(5, 3, 17, 9, PIXEL(1, 2, 3, 2));
    Expected.Rect(9, 6, 17, 20, PIXEL(1, 2, 3, 3));
    for (UINT k = 0; k < PIXELS; ++k)
    {
        const UINT x = k % SIDE, y = k / SIDE;
        const bool Third = x >= 9 && x < 26 && y >= 6 && y < 26;

        Numbers[k] = 7 + (x >= 5 && x < 22 && y >= 3 && y < 12 ? 200 : 0) + (Third ? 300 : 0);
        Colors[k] = Third ? PIXEL(x, y, 3, 9) : PIXEL(51, 102, 153, 204);
    }
    T.Expect(Expected);
    ExpectTexels(T, "numbers", NumberImage, 0, SIDE, SIDE, 1, 1, Numbers);
    ExpectTexels(T, "colors", ColorImage, 1, SIDE, SIDE, 1, 1, Colors);
    ExpectTexels(T, "other slice", ColorImage, 0, SIDE, SIDE, 1, 1, Rest);
}

/* The counterpart of TextureUnbound for a compute shader, whose descriptors the shader completes. */
static void ComputeUnbound(Test &T)
{
    static const char Source[] =
        "RWByteAddressBuffer Out : register(u0);\n"
        "RWTexture1D<uint> Line : register(u1);\n"
        "RWTexture2D<uint> Image : register(u2);\n"
        "RWTexture2DArray<int> Images : register(u3);\n"
        "RWTexture3D<uint> Volume : register(u4);\n"
        "Texture2D<float4> Colors : register(t0);\n"
        "Texture2DArray<uint> Slices : register(t1);\n"
        "Texture3D<float4> Cells : register(t2);\n"
        "TextureCube<float4> Sides : register(t3);\n"
        "SamplerState Nearest : register(s0);\n"
        "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) {\n"
        "  uint bad = 0, w = 0, h = 0, d = 0;\n"
        "  if (any(Colors.Load(int3(id.xy, 0))) || Slices.Load(int4(id.xy, 0, 0)) != 0) bad |= 1;\n"
        "  if (any(Colors.SampleLevel(Nearest, id.xy / 8.0, 0)) || any(Cells.SampleLevel(Nearest, id.xyz / 8.0, 0))) bad |= 2;\n"
        "  if (any(Sides.SampleLevel(Nearest, float3(1, id.xy / 8.0), 0))) bad |= 4;\n"
        "  if (Line[id.x] != 0 || Image[id.xy] != 0 || Images[id] != 0 || Volume[id] != 0) bad |= 8;\n"
        "  Image.GetDimensions(w, h); if (w || h) bad |= 16;\n"
        "  Volume.GetDimensions(w, h, d); if (w || h || d) bad |= 32;\n"
        "  Line[id.x] = 1; Image[id.xy] = 1; Images[id] = 1; Volume[id] = 1;\n"
        "  Out.InterlockedAdd(0, 1); Out.InterlockedOr(4, bad); }\n";
    const UINT Expected[4] = {64};
    ID3D11Buffer *Out = Zeros(T, 4);
    ID3D11SamplerState *Nearest = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);

    T.CsUav(0, RawView(T, Out, 4));
    T.Cs(Source);
    if (T.Bad())
        return;
    T.Ctx->CSSetSamplers(0, 1, &Nearest);
    T.Dispatch(1);
    T.ExpectWords("threads and failed checks", Out, Expected, 4);
}

const Case OmUavCases[] =
{
    /* The simple ones first, so that a hang in a later one costs least. */
    {"om_uav_slots_1", OM, OneTarget, "one target and seven UAVs"},
    {"om_uav_slots_0", OM, NoTarget, "eight UAVs, u0 included, without a target"},
    {"om_uav_slots_4", OM, FourTargets, "four targets and four UAVs"},
    {"om_uav_slots_7", OM, SevenTargets, "seven targets and one UAV"},
    {"om_uav_types", OM, Types, "loads and stores of raw, structured and typed views with an offset"},
    {"om_uav_atomics", OM, Atomics, "all atomics, and every returned value once"},
    {"om_uav_bounds", OM, Bounds, "accesses past the end of a view, and slots without a view"},
    {"om_uav_color_mask", OM, ColorMask, "no color is written, by the mask or by the shader"},
    {"om_uav_target_kinds", OM, TargetKinds, "an integer target, and blending with two colors"},
    {"om_uav_discard", OM, Discard, "stores before and after a discard"},
    {"om_uav_depth_late", OM, LateDepth, "the shader also runs where the depth test fails"},
    {"om_uav_depth_early", OM, EarlyDepth, "earlydepthstencil: it runs only where the test passes"},
    {"om_uav_depth_writes", OM, DepthWrites, "depth from the shader, and after a discard with both orders"},
    {"om_uav_draw_calls", OM, DrawCalls, "indexed, instanced and indirect draws"},
    {"om_uav_resources", OM | GATE_SRV_EXT, Resources, "together with constants, a sampler and textures up to t100"},
    {"om_uav_queries", OM, Queries, "occlusion queries of three draws"},
    {"om_uav_predicate", OM, Predicates, "a skipped draw stores nothing"},
    {"om_uav_predicate_gpu", OM | GATE_PREDICATE | OPT_IN, Predicates, "same, the GPU decides"},
    {"om_uav_draw_to_draw", OM, DrawToDraw, "24 draws read what the one before stored"},
    {"om_uav_indirect", OM, DrawFromStores, "stores become vertices, arguments and a resource"},
    {"om_uav_turns", OM | GATE_COMPUTE, Turns, "clears, draws, dispatches and copies on one buffer"},
    {"om_uav_rebinding", OM, Rebinding, "which views stay when targets or views change"},
    {"om_uav_gs", OM | GS, FromGs, "behind a geometry shader"},
    {"om_uav_gs_so", OM | SOGS, FromGsWithSo, "same, with stream output"},
    {"om_uav_msaa", OM | GATE_MSAA, SampleShading, "4 samples: runs per pixel and per sample"},
    {"om_uav_msaa_depth_late", OM_MSAA, LateDepthSamples, "om_uav_depth_late with 4 samples"},
    {"om_uav_msaa_depth_early", OM_MSAA, EarlyDepthSamples, "om_uav_depth_early with 4 samples"},
    {"om_uav_texture", OM, Texture, "stores and loads of one RWTexture2D"},
    {"om_uav_texture_kinds", OM, TextureKinds, "textures of all dimensions, and arrays with an offset"},
    {"om_uav_texture_levels", OM, TextureLevels, "views of single mip levels"},
    {"om_uav_texture_slices", OM, VolumeSlices, "a view of some depth slices"},
    {"om_uav_texture_atomics", OM, TextureAtomics, "all atomics on textures"},
    {"om_uav_texture_bounds", OM, TextureBounds, "accesses past every edge of a texture"},
    {"om_uav_format_textures", OM, FormatTextures, "stores into RWTexture2D of every format"},
    {"om_uav_format_buffers", OM, FormatBuffers, "stores into RWBuffer of every format"},
    {"om_uav_dimensions", OM, Dimensions, "GetDimensions of textures and buffers"},
    {"om_uav_texture_turns", OM | GATE_COMPUTE, TextureTurns, "one texture as target, UAV and resource"},
    {"om_uav_counters", OM | GATE_COMPUTE, Counters, "IncrementCounter and DecrementCounter with initial counts"},
    {"om_uav_append", OM, AppendConsume, "append and consume with initial counts"},
    {"om_uav_append_draw", OM, AppendedInstances, "appended elements become the instances of a draw"},
    {"om_uav_helpers", OM, Helpers, "derivatives and Sample: only covered pixels store and count"},
    {"om_uav_texture_clears", OM, TextureClears, "clears of bound textures between draws"},
    {"om_uav_texture_unbound", OM, TextureUnbound, "texture slots without a view"},
    {"om_uav_compute_unbound", OM | GATE_COMPUTE, ComputeUnbound, "same in a compute shader, resources included"},
};
const UINT OmUavCaseCount = ARRAYSIZE(OmUavCases);
