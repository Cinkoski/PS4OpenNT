/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Compute shaders: dispatch, UAVs, shared memory, atomics and counters
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Results go to a structured buffer in u0 unless a case is about another kind of UAV.
 * No shader has a loop whose end depends on memory, so a wrong value cannot hang the GPU.
 */
#include "test.h"

enum { CS = GATE_FL11 | GATE_COMPUTE };

static ID3D11Buffer *Structured(Test &T, UINT Bind, const void *Data, UINT Count, UINT Stride)
{
    return T.Buffer(Bind, Data, Count * Stride, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, Stride);
}

/* Bind a structured buffer of Count untouched elements. */
static ID3D11Buffer *Output(Test &T, UINT Slot, UINT Count, UINT Stride = 4)
{
    ID3D11Buffer *Result = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, Count * Stride,
                                          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, Stride);

    T.CsUav(Slot, T.Uav(Result));
    return Result;
}

static ID3D11Buffer *Raw(Test &T, UINT Bind, const void *Data, UINT Bytes)
{
    return T.Buffer(Bind, Data, Bytes, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
}

static ID3D11UnorderedAccessView *BufferUav(Test &T, ID3D11Buffer *Buffer, DXGI_FORMAT Format, UINT First, UINT Count,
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

static void Constants(Test &T, UINT Slot, const UINT *Values, UINT Count)
{
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, Count * 4);

    if (!T.Bad())
        T.Ctx->CSSetConstantBuffers(Slot, 1, &Buffer);
}

static UINT *Filled(Test &T, UINT Count)
{
    UINT *Words = (UINT *)T.Memory(Count * sizeof(UINT));

    for (UINT i = 0; i < Count; ++i)
        Words[i] = FILL;
    return Words;
}

/* Values must be First, First + 1, ... in any order. */
static void ExpectPermutation(Test &T, const char *What, const UINT *Values, UINT Stride, UINT First, UINT Count)
{
    BYTE *Seen;

    if (T.Bad())
        return;
    Seen = (BYTE *)T.Memory(Count);
    for (UINT i = 0; i < Count; ++i)
    {
        UINT Value = Values[i * Stride];
        if (Value - First >= Count || Seen[Value - First]++)
        {
            T.Fail("%s: value %u of %u is %08x, %s", What, i, Count, Value,
                   Value - First >= Count ? "out of range" : "the second time");
            return;
        }
    }
}

/* -------------------------------------------------------------- dispatch -- */

static const char IdsCs[] =
    "RWStructuredBuffer<uint4> Out : register(u0);\n"
    "uint Pack(uint3 v) { return v.x | v.y << 8 | v.z << 16; }\n"
    "[numthreads(TX, TY, TZ)]\n"
    "void main(uint3 d : SV_DispatchThreadID, uint3 g : SV_GroupID, uint3 t : SV_GroupThreadID, uint i : SV_GroupIndex) {\n"
    "  Out[d.x + d.y * SX + d.z * SX * SY] = uint4(Pack(d), Pack(g), Pack(t), i); }\n";

struct Grid
{
    UINT Threads[3], Groups[3];
};

/* All thread numbers of one dispatch. Dispatch or the arguments at Offset start it. */
static void RunGrid(Test &T, const Grid &G, ID3D11Buffer *Arguments = NULL, UINT Offset = 0, bool Nothing = false)
{
    char Text[5][16], What[80];
    const UINT X = G.Threads[0] * G.Groups[0], Y = G.Threads[1] * G.Groups[1], Z = G.Threads[2] * G.Groups[2];
    const UINT Total = X * Y * Z + 8;
    const D3D_SHADER_MACRO Macros[] =
    {
        {"TX", Text[0]}, {"TY", Text[1]}, {"TZ", Text[2]}, {"SX", Text[3]}, {"SY", Text[4]}, {NULL, NULL}
    };
    UINT *Expected;

    for (UINT i = 0; i < 3; ++i)
        sprintf(Text[i], "%u", G.Threads[i]);
    sprintf(Text[3], "%u", X);
    sprintf(Text[4], "%u", Y);
    sprintf(What, "%ux%ux%u groups of %ux%ux%u threads", G.Groups[0], G.Groups[1], G.Groups[2],
            G.Threads[0], G.Threads[1], G.Threads[2]);
    ID3D11Buffer *Out = Output(T, 0, Total, 16);
    T.Cs(IdsCs, Macros);
    if (T.Bad())
        return;
    if (Arguments)
        T.Ctx->DispatchIndirect(Arguments, Offset);
    else
        T.Dispatch(G.Groups[0], G.Groups[1], G.Groups[2]);

    Expected = Filled(T, Total * 4);
    for (UINT n = 0; !Nothing && n < X * Y * Z; ++n)
    {
        const UINT d[3] = {n % X, n / X % Y, n / X / Y};
        UINT Group = 0, Thread = 0, All = 0;
        for (UINT i = 0; i < 3; ++i)
        {
            All |= d[i] << (8 * i);
            Group |= d[i] / G.Threads[i] << (8 * i);
            Thread |= d[i] % G.Threads[i] << (8 * i);
        }
        Expected[n * 4] = All;
        Expected[n * 4 + 1] = Group;
        Expected[n * 4 + 2] = Thread;
        Expected[n * 4 + 3] = ((Thread >> 16) * G.Threads[1] + ((Thread >> 8) & 255)) * G.Threads[0] + (Thread & 255);
    }
    T.ExpectWords(What, Out, Expected, Total * 4);
}

static void Dispatch(Test &T)
{
    static const Grid Grids[] =
    {
        {{1, 1, 1}, {1, 1, 1}}, {{1, 1, 1}, {5, 3, 2}}, {{64, 1, 1}, {3, 1, 1}}, {{4, 3, 2}, {3, 4, 5}},
        {{7, 5, 3}, {2, 3, 2}}, {{1, 64, 1}, {2, 2, 2}},
    };

    for (UINT i = 0; i < ARRAYSIZE(Grids); ++i)
        RunGrid(T, Grids[i]);
}

/* 1024 threads are the most that a group can have. */
static void LargeGroups(Test &T)
{
    static const Grid Grids[] = {{{16, 8, 8}, {2, 2, 1}}, {{32, 32, 1}, {3, 1, 2}}, {{10, 10, 10}, {1, 2, 1}}};

    for (UINT i = 0; i < ARRAYSIZE(Grids); ++i)
        RunGrid(T, Grids[i]);
}

static void DispatchIndirect(Test &T)
{
    static const UINT Arguments[] = {9, 9, 9, 3, 4, 5, 0, 4, 5, 2, 1, 1};
    static const Grid Full = {{4, 3, 2}, {3, 4, 5}}, Small = {{64, 1, 1}, {2, 1, 1}};
    ID3D11Buffer *Buffer = T.Buffer(0, Arguments, sizeof(Arguments), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);

    RunGrid(T, Full, Buffer, 12);
    RunGrid(T, Full, Buffer, 24, true);     /* A zero makes no group. */
    RunGrid(T, Small, Buffer, 36);
}

/* The arguments come from another dispatch, without a wait of the CPU between them. */
static void DispatchIndirectFromCs(Test &T)
{
    static const Grid G = {{4, 3, 2}, {3, 4, 5}};
    static const UINT Zeros[8] = {};
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Zeros, sizeof(Zeros),
                                    D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);

    T.CsUav(0, T.BufferUav(Buffer, DXGI_FORMAT_R32_UINT, 8));
    T.Cs("RWBuffer<uint> Out : register(u0);\n"
         "[numthreads(3, 1, 1)] void main(uint i : SV_GroupIndex) { Out[4 + i] = 3 + i; }\n");
    T.Dispatch(1);
    T.CsUav(0, NULL);
    RunGrid(T, G, Buffer, 16);
}

/* 500 dispatches, each with its own constants, and each reads what the last one wrote. */
static void ManyDispatches(Test &T)
{
    enum { COUNT = 500, WORDS = 64 };
    UINT Expected[WORDS], Values[4] = {};
    ID3D11Buffer *Constant;

    for (UINT i = 0; i < WORDS; ++i)
        Expected[i] = 0;
    ID3D11Buffer *Out = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Expected, WORDS, 4);
    T.CsUav(0, T.Uav(Out));
    Constant = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
    T.Cs("cbuffer C : register(b0) { uint n; };\n"
         "RWStructuredBuffer<uint> Out : register(u0);\n"
         "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) { Out[i] = Out[i] * 3 + (n ^ i); }\n");
    if (T.Bad())
        return;
    T.Ctx->CSSetConstantBuffers(0, 1, &Constant);
    for (UINT n = 0; n < COUNT; ++n)
    {
        Values[0] = n;
        T.Ctx->UpdateSubresource(Constant, 0, NULL, Values, 0, 0);
        T.Dispatch(1);
        for (UINT i = 0; i < WORDS; ++i)
            Expected[i] = Expected[i] * 3 + (n ^ i);
    }
    T.ExpectWords("after 500 dispatches", Out, Expected, WORDS);
}

/* ---------------------------------------------------------- buffer UAVs -- */

static UINT FloatBits(float Value)
{
    UINT Bits;

    memcpy(&Bits, &Value, sizeof(Bits));
    return Bits;
}

/* The view starts at element 4 and ends before the last 4; the shader also writes behind it. */
static void TypedBuffers(Test &T)
{
    static const struct
    {
        DXGI_FORMAT Format;
        const char *Name, *Type, *Value;
        UINT Words;
    } Kinds[] =
    {
        {DXGI_FORMAT_R32_UINT, "R32_UINT", "uint", "i * 7 + 1", 1},
        {DXGI_FORMAT_R32_SINT, "R32_SINT", "int", "-(int)i - 1", 1},
        {DXGI_FORMAT_R32_FLOAT, "R32_FLOAT", "float", "i * 0.5", 1},
        {DXGI_FORMAT_R32G32B32A32_UINT, "R32G32B32A32_UINT", "uint4", "uint4(i, i + 1, i * 3, ~i)", 4},
        {DXGI_FORMAT_R32G32B32A32_FLOAT, "R32G32B32A32_FLOAT", "float4", "float4(i, i * 0.5, -(float)i, 1)", 4},
        {DXGI_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", "unorm float4", "float4(i, 255 - i, 51, 255) / 255.0", 1},
        {DXGI_FORMAT_R16G16_UINT, "R16G16_UINT", "uint2", "uint2(i, 1000 + i)", 1},
    };

    for (UINT k = 0; k < ARRAYSIZE(Kinds) && !T.Bad(); ++k)
    {
        enum { COUNT = 64 };
        const UINT Words = Kinds[k].Words;
        const D3D_SHADER_MACRO Macros[] = {{"TYPE", Kinds[k].Type}, {"VALUE", Kinds[k].Value}, {NULL, NULL}};
        ID3D11Buffer *Out = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, COUNT * Words * 4);
        UINT *Expected = Filled(T, COUNT * Words);

        T.CsUav(0, BufferUav(T, Out, Kinds[k].Format, 4, COUNT - 8));
        T.Cs("RWBuffer<TYPE> Out : register(u0);\n"
             "[numthreads(16, 1, 1)] void main(uint3 d : SV_DispatchThreadID) { uint i = d.x; Out[i] = VALUE; }\n",
             Macros);
        T.Dispatch(5);
        for (UINT i = 0; i < COUNT - 8; ++i)
        {
            const UINT Values[][4] =
            {
                {i * 7 + 1}, {~i}, {FloatBits(i * 0.5f)}, {i, i + 1, i * 3, ~i},
                {FloatBits((float)i), FloatBits(i * 0.5f), FloatBits(-(float)i), FloatBits(1)},
                {PIXEL(i, 255 - i, 51, 255)}, {i | (1000 + i) << 16},
            };
            memcpy(Expected + (i + 4) * Words, Values[k], Words * 4);
        }
        /* Shaders may give minus zero for -(float)0. */
        if (Kinds[k].Format == DXGI_FORMAT_R32G32B32A32_FLOAT && !T.Bad())
        {
            const UINT *Got = T.ReadBuffer(Out, COUNT * Words * 4);
            if (Got && Got[4 * Words + 2] == 0)
                Expected[4 * Words + 2] = 0;
        }
        T.ExpectWords(Kinds[k].Name, Out, Expected, COUNT * Words);
    }
}

/* Reads and writes of one to four words, at offsets that are not a multiple of 16. */
static void RawBuffer(Test &T)
{
    enum { WORDS = 512, FIRST = 64, VIEW = 384 };
    UINT *Initial = (UINT *)T.Memory(WORDS * 4), *Expected = (UINT *)T.Memory(WORDS * 4);
    ID3D11Buffer *Buffer;

    for (UINT i = 0; i < WORDS; ++i)
        Expected[i] = Initial[i] = 0x1000 + i;
    Buffer = Raw(T, D3D11_BIND_UNORDERED_ACCESS, Initial, WORDS * 4);
    T.CsUav(0, BufferUav(T, Buffer, DXGI_FORMAT_R32_TYPELESS, FIRST, VIEW, D3D11_BUFFER_UAV_FLAG_RAW));
    T.Cs("RWByteAddressBuffer B : register(u0);\n"
         "[numthreads(16, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  uint a = d.x * 40;\n"
         "  uint v1 = B.Load(a); uint2 v2 = B.Load2(a + 4); uint3 v3 = B.Load3(a + 12); uint4 v4 = B.Load4(a + 24);\n"
         "  B.Store(a, v1 * 2); B.Store2(a + 4, v2.yx); B.Store3(a + 12, v3.zxy); B.Store4(a + 24, v4.wzyx + 1); }\n");
    T.Dispatch(3);      /* The last threads are outside of the view. */
    for (UINT i = 0; i < 38; ++i)
    {
        const UINT *From = Initial + FIRST + i * 10;
        UINT *To = Expected + FIRST + i * 10;
        const UINT Values[10] =
        {
            From[0] * 2, From[2], From[1], From[5], From[3], From[4], From[9] + 1, From[8] + 1, From[7] + 1, From[6] + 1
        };
        memcpy(To, Values, sizeof(Values));
    }
    /* Thread 38 straddles the end: four words are inside. Direct3D drops the others. */
    const UINT *Got = T.ReadBuffer(Buffer, WORDS * 4);
    if (Got)
        for (UINT i = FIRST + 380; i < FIRST + VIEW; ++i)
            Expected[i] = Got[i];
    T.ExpectWords("raw buffer", Buffer, Expected, WORDS);
}

/* 28-byte structures with an offset; the shader moves members and leaves one alone. */
static void StructuredBuffer(Test &T)
{
    enum { COUNT = 96, WORDS = 7, FIRST = 16, VIEW = 64 };
    UINT *Initial = (UINT *)T.Memory(COUNT * WORDS * 4), *Expected = (UINT *)T.Memory(COUNT * WORDS * 4);
    ID3D11Buffer *Buffer;

    for (UINT i = 0; i < COUNT * WORDS; ++i)
        Expected[i] = Initial[i] = 0x2000 + i;
    Buffer = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Initial, COUNT, WORDS * 4);
    T.CsUav(0, BufferUav(T, Buffer, DXGI_FORMAT_UNKNOWN, FIRST, VIEW));
    T.Cs("struct S { uint a; uint3 b; uint2 c; uint d; };\n"
         "RWStructuredBuffer<S> B : register(u0);\n"
         "[numthreads(16, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  S s = B[d.x]; B[d.x].a = s.d; B[d.x].b = s.b.zxy + d.x; B[d.x].c.y = s.a; }\n");
    T.Dispatch(5);      /* The last group is outside of the view. */
    for (UINT i = 0; i < VIEW; ++i)
    {
        const UINT *From = Initial + (FIRST + i) * WORDS;
        UINT *To = Expected + (FIRST + i) * WORDS;
        To[0] = From[6];
        To[1] = From[3] + i;
        To[2] = From[1] + i;
        To[3] = From[2] + i;
        To[5] = From[0];
    }
    T.ExpectWords("structured buffer", Buffer, Expected, COUNT * WORDS);
}

/* Eight UAVs of different kinds in one shader; feature level 11_0 has no more. */
static void EightUavs(Test &T)
{
    enum { COUNT = 32 };
    ID3D11Buffer *Buffers[8];
    UINT *Expected = Filled(T, COUNT);
    char What[16];

    for (UINT i = 0; i < 8; ++i)
    {
        if (i % 4 == 0)
            Buffers[i] = Output(T, i, COUNT);
        else
        {
            Buffers[i] = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, COUNT * 4,
                                        i % 4 == 1 ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0);
            T.CsUav(i, i % 4 == 1 ? BufferUav(T, Buffers[i], DXGI_FORMAT_R32_TYPELESS, 0, COUNT, D3D11_BUFFER_UAV_FLAG_RAW)
                                  : T.BufferUav(Buffers[i], DXGI_FORMAT_R32_UINT, COUNT));
        }
    }
    T.Cs("RWStructuredBuffer<uint> U0 : register(u0); RWByteAddressBuffer U1 : register(u1);\n"
         "RWBuffer<uint> U2 : register(u2); RWBuffer<uint> U3 : register(u3);\n"
         "RWStructuredBuffer<uint> U4 : register(u4); RWByteAddressBuffer U5 : register(u5);\n"
         "RWBuffer<uint> U6 : register(u6); RWBuffer<uint> U7 : register(u7);\n"
         "[numthreads(16, 1, 1)] void main(uint i : SV_GroupIndex) {\n"
         "  U0[i] = i; U1.Store(i * 4, 100 + i); U2[i] = 200 + i; U3[i] = 300 + i;\n"
         "  U4[i] = 400 + i; U5.Store(i * 4, 500 + i); U6[i] = 600 + i; U7[i] = 700 + i; }\n");
    T.Dispatch(1);
    for (UINT i = 0; i < 8; ++i)
    {
        for (UINT k = 0; k < 16; ++k)
            Expected[k] = i * 100 + k;
        sprintf(What, "u%u", i);
        T.ExpectWords(What, Buffers[i], Expected, COUNT);
    }
}

/* --------------------------------------------------------- texture UAVs -- */

/* Compare one mip and slice of a texture whose texels have Words words. */
static void ExpectTexels(Test &T, const char *What, ID3D11Resource *Texture, UINT Subresource, UINT Width, UINT Height,
                         UINT Depth, UINT Words, const UINT *Expected)
{
    const UINT *Got = (const UINT *)T.ReadTexels(Texture, Subresource, Width, Height, Depth, Words * 4);
    const UINT Total = Width * Height * Depth * Words;
    UINT Wrong = 0, First = 0;

    if (T.Bad())
        return;
    for (UINT i = 0; i < Total; ++i)
        if (Got[i] != Expected[i] && Wrong++ == 0)
            First = i;
    if (Wrong)
        T.Fail("%s subresource %u: %u of %u words wrong, first in texel (%u,%u,%u) word %u: got %08x, expected %08x",
               What, Subresource, Wrong, Total, First / Words % Width, First / Words / Width % Height,
               First / Words / Width / Height, First % Words, Got[First], Expected[First]);
}

static ID3D11UnorderedAccessView *Texture2dUav(Test &T, ID3D11Texture2D *Texture, DXGI_FORMAT Format, UINT Mip,
                                               UINT First, UINT Count, bool Array)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = Array ? D3D11_UAV_DIMENSION_TEXTURE2DARRAY : D3D11_UAV_DIMENSION_TEXTURE2D;
    if (Array)
    {
        Desc.Texture2DArray.MipSlice = Mip;
        Desc.Texture2DArray.FirstArraySlice = First;
        Desc.Texture2DArray.ArraySize = Count;
    }
    else
        Desc.Texture2D.MipSlice = Mip;
    return T.Uav(Texture, &Desc);
}

static void Texture1d(Test &T)
{
    enum { WIDTH = 60, SLICES = 5 };
    D3D11_TEXTURE1D_DESC Desc = {WIDTH, 1, 1, DXGI_FORMAT_R32_UINT, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC View = {};
    ID3D11Texture1D *Line, *Lines;
    UINT Expected[WIDTH];

    Line = T.Texture1d(Desc);
    Desc.ArraySize = SLICES;
    Lines = T.Texture1d(Desc);
    T.CsUav(0, T.Uav(Line));
    View.Format = DXGI_FORMAT_R32_UINT;
    View.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE1DARRAY;
    View.Texture1DArray.FirstArraySlice = 1;
    View.Texture1DArray.ArraySize = SLICES - 1;
    T.CsUav(1, T.Uav(Lines, &View));
    T.Cs("RWTexture1D<uint> A : register(u0); RWTexture1DArray<uint> B : register(u1);\n"
         "[numthreads(4, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  if (d.y == 0) A[d.x] = d.x * 3 + 5; B[d.xy] = d.x | (d.y + 1) << 8; }\n");
    T.Dispatch(WIDTH / 4, SLICES - 1);
    for (UINT i = 0; i < WIDTH; ++i)
        Expected[i] = i * 3 + 5;
    ExpectTexels(T, "Texture1D", Line, 0, WIDTH, 1, 1, 1, Expected);
    for (UINT s = 1; s < SLICES; ++s)
    {
        for (UINT i = 0; i < WIDTH; ++i)
            Expected[i] = i | s << 8;
        ExpectTexels(T, "Texture1DArray", Lines, s, WIDTH, 1, 1, 1, Expected);
    }
}

static void Texture2d(Test &T)
{
    static const struct
    {
        DXGI_FORMAT Format;
        const char *Name, *Type, *Value;
        UINT Words;
    } Kinds[] =
    {
        {DXGI_FORMAT_R32_UINT, "R32_UINT", "uint", "d.x | d.y << 16", 1},
        {DXGI_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM", "unorm float4", "float4(d.x, d.y, 51, 255) / 255.0", 1},
        {DXGI_FORMAT_R16G16B16A16_FLOAT, "R16G16B16A16_FLOAT", "float4", "float4(1, 0.5, -2, 0)", 2},
        {DXGI_FORMAT_R32G32B32A32_FLOAT, "R32G32B32A32_FLOAT", "float4", "float4(d.x, d.y, 0.25, 1)", 4},
    };
    enum { WIDTH = 56, HEIGHT = 40 };

    for (UINT k = 0; k < ARRAYSIZE(Kinds) && !T.Bad(); ++k)
    {
        const UINT Words = Kinds[k].Words;
        const D3D_SHADER_MACRO Macros[] = {{"TYPE", Kinds[k].Type}, {"VALUE", Kinds[k].Value}, {NULL, NULL}};
        ID3D11Texture2D *Texture = T.Texture(Kinds[k].Format, WIDTH, HEIGHT, 1, D3D11_BIND_UNORDERED_ACCESS);
        UINT *Expected = (UINT *)T.Memory(WIDTH * HEIGHT * Words * 4);

        T.CsUav(0, T.Uav(Texture));
        T.Cs("RWTexture2D<TYPE> Out : register(u0);\n"
             "[numthreads(8, 8, 1)] void main(uint3 d : SV_DispatchThreadID) { Out[d.xy] = VALUE; }\n", Macros);
        T.Dispatch(WIDTH / 8 + 1, HEIGHT / 8);     /* The last column of groups is outside. */
        for (UINT i = 0; i < WIDTH * HEIGHT; ++i)
        {
            const UINT x = i % WIDTH, y = i / WIDTH;
            const UINT Values[][4] =
            {
                {x | y << 16}, {PIXEL(x, y, 51, 255)}, {0x38003c00, 0x0000c000},
                {FloatBits((float)x), FloatBits((float)y), FloatBits(0.25f), FloatBits(1)},
            };
            memcpy(Expected + i * Words, Values[k], Words * 4);
        }
        ExpectTexels(T, Kinds[k].Name, Texture, 0, WIDTH, HEIGHT, 1, Words, Expected);
    }
}

/* Slices 2 to 5 of an array, and mip 1 of a texture; the rest stays. */
static void Texture2dViews(Test &T)
{
    enum { SIZE = 32, SLICES = 7 };
    UINT *Initial = Filled(T, SIZE * SIZE * SLICES), *Expected = (UINT *)T.Memory(SIZE * SIZE * 4);
    ID3D11Texture2D *Array = T.Texture(DXGI_FORMAT_R32_UINT, SIZE, SIZE, SLICES, D3D11_BIND_UNORDERED_ACCESS,
                                       Initial, SIZE * 4);
    ID3D11Texture2D *Mips = T.Mips(DXGI_FORMAT_R32_UINT, SIZE, SIZE, 3, 2, D3D11_BIND_UNORDERED_ACCESS);

    T.CsUav(0, Texture2dUav(T, Array, DXGI_FORMAT_R32_UINT, 0, 2, 4, true));
    for (UINT m = 0; m < 3; ++m)
        T.CsUav(1 + m, Texture2dUav(T, Mips, DXGI_FORMAT_R32_UINT, m, 1, 1, true));
    T.Cs("RWTexture2DArray<uint> A : register(u0); RWTexture2DArray<uint> M0 : register(u1);\n"
         "RWTexture2DArray<uint> M1 : register(u2); RWTexture2DArray<uint> M2 : register(u3);\n"
         "[numthreads(8, 8, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  uint v = d.x | d.y << 8; A[d] = v | (d.z + 1) << 16;\n"
         "  if (d.z == 0) { M0[d] = v | 0x100000; M1[d] = v | 0x200000; M2[d] = v | 0x300000; } }\n");
    T.Dispatch(SIZE / 8, SIZE / 8, 4);
    for (UINT s = 0; s < SLICES; ++s)
    {
        for (UINT i = 0; i < SIZE * SIZE; ++i)
            Expected[i] = s >= 2 && s < 6 ? i % SIZE | i / SIZE << 8 | (s - 1) << 16 : FILL;
        ExpectTexels(T, "array", Array, s, SIZE, SIZE, 1, 1, Expected);
    }
    for (UINT m = 0; m < 3; ++m)
    {
        const UINT Size = SIZE >> m;
        for (UINT i = 0; i < Size * Size; ++i)
            Expected[i] = i % Size | i / Size << 8 | (m + 1) << 20;
        ExpectTexels(T, "mips of slice 1", Mips, 3 + m, Size, Size, 1, 1, Expected);
    }
}

static void Volume(Test &T, UINT First, UINT Count)
{
    enum { WIDTH = 24, HEIGHT = 16, DEPTH = 10 };
    UINT *Expected = Filled(T, WIDTH * HEIGHT * DEPTH);
    D3D11_TEXTURE3D_DESC Desc = {WIDTH, HEIGHT, DEPTH, 1, DXGI_FORMAT_R32_UINT, D3D11_USAGE_DEFAULT,
                                 D3D11_BIND_UNORDERED_ACCESS, 0, 0};
    D3D11_SUBRESOURCE_DATA Initial = {Expected, WIDTH * 4, WIDTH * HEIGHT * 4};
    D3D11_UNORDERED_ACCESS_VIEW_DESC View = {};
    ID3D11Texture3D *Volume = T.Texture3d(Desc, &Initial);

    View.Format = DXGI_FORMAT_R32_UINT;
    View.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
    View.Texture3D.FirstWSlice = First;
    View.Texture3D.WSize = Count;
    T.CsUav(0, T.Uav(Volume, &View));
    T.Cs("RWTexture3D<uint> Out : register(u0);\n"
         "[numthreads(4, 4, 1)] void main(uint3 d : SV_DispatchThreadID) { Out[d] = d.x | d.y << 8 | d.z << 16; }\n");
    T.Dispatch(WIDTH / 4, HEIGHT / 4, Count);
    if (T.Bad())
        return;
    for (UINT z = 0; z < Count; ++z)
        for (UINT y = 0; y < HEIGHT; ++y)
            for (UINT x = 0; x < WIDTH; ++x)
                Expected[((z + First) * HEIGHT + y) * WIDTH + x] = x | y << 8 | z << 16;
    ExpectTexels(T, "Texture3D", Volume, 0, WIDTH, HEIGHT, DEPTH, 1, Expected);
}

static void Texture3d(Test &T) { Volume(T, 0, 10); }
static void Texture3dSlices(Test &T) { Volume(T, 3, 5); }

/* The two clears convert the values, and touch only the view. */
static void Clears(Test &T)
{
    enum { WORDS = 64, SIZE = 16 };
    static const UINT Bits[4] = {0x12345678, 2, 3, 4};
    static const float Floats[4] = {1.0f, 0.2f, 0.0f, 0.4f};
    UINT Expected[SIZE * SIZE];
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, WORDS * 4);
    ID3D11Texture2D *Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 1, D3D11_BIND_UNORDERED_ACCESS);
    ID3D11UnorderedAccessView *BufferView = BufferUav(T, Buffer, DXGI_FORMAT_R32_UINT, 16, 32);
    ID3D11UnorderedAccessView *TextureView = T.Uav(Texture);

    if (T.Bad())
        return;
    T.Ctx->ClearUnorderedAccessViewUint(BufferView, Bits);
    T.Ctx->ClearUnorderedAccessViewFloat(TextureView, Floats);
    for (UINT i = 0; i < WORDS; ++i)
        Expected[i] = i >= 16 && i < 48 ? Bits[0] : FILL;
    T.ExpectWords("ClearUnorderedAccessViewUint", Buffer, Expected, WORDS);
    for (UINT i = 0; i < SIZE * SIZE; ++i)
        Expected[i] = PIXEL(255, 51, 0, 102);
    ExpectTexels(T, "ClearUnorderedAccessViewFloat", Texture, 0, SIZE, SIZE, 1, 1, Expected);
}

/* -------------------------------------------------------- shared memory -- */

/* Threads write a group's memory, wait, and read what their neighbors wrote. */
static void SharedMemory(Test &T)
{
    enum { GROUPS = 9, THREADS = 256 };
    UINT *Expected = (UINT *)T.Memory(GROUPS * THREADS * 4);
    ID3D11Buffer *Out = Output(T, 0, GROUPS * THREADS);

    T.Cs("struct S { uint a; uint2 b; };\n"
         "groupshared uint G[256]; groupshared S Z[256];\n"
         "RWStructuredBuffer<uint> Out : register(u0);\n"
         "[numthreads(16, 16, 1)] void main(uint i : SV_GroupIndex, uint3 g : SV_GroupID) {\n"
         "  G[i] = i * 3 + g.x * 1000; Z[i].a = i; Z[i].b = uint2(i * 5, g.x);\n"
         "  GroupMemoryBarrierWithGroupSync();\n"
         "  uint n = 255 - i, k = (i + 100) & 255; uint v = G[n] + Z[k].b.x * 7 + Z[k].b.y * 100000 + Z[n].a;\n"
         "  GroupMemoryBarrierWithGroupSync();\n"
         "  G[k] = v; GroupMemoryBarrierWithGroupSync();\n"
         "  Out[g.x * 256 + i] = G[i]; }\n");
    T.Dispatch(GROUPS);
    for (UINT g = 0; g < GROUPS; ++g)
        for (UINT i = 0; i < THREADS; ++i)
        {
            const UINT k = (i + 100) & 255, n = 255 - i;
            Expected[g * THREADS + k] = n * 3 + g * 1000 + k * 5 * 7 + g * 100000 + n;
        }
    T.ExpectWords("group shared memory", Out, Expected, GROUPS * THREADS);
}

/* All 32 KB, by the largest group. */
static void SharedMemoryFull(Test &T)
{
    enum { GROUPS = 4, THREADS = 1024 };
    UINT *Expected = (UINT *)T.Memory(GROUPS * THREADS * 4);
    ID3D11Buffer *Out = Output(T, 0, GROUPS * THREADS);

    T.Cs("groupshared uint G[8192];\n"
         "RWStructuredBuffer<uint> Out : register(u0);\n"
         "[numthreads(1024, 1, 1)] void main(uint i : SV_GroupIndex, uint3 g : SV_GroupID) {\n"
         "  [unroll] for (uint k = 0; k < 8; ++k) G[k * 1024 + i] = (k * 1024 + i) * (g.x + 1);\n"
         "  GroupMemoryBarrierWithGroupSync();\n"
         "  uint s = 0; [unroll] for (uint n = 0; n < 8; ++n) s += G[8191 - (n * 1024 + i)] * (n + 1);\n"
         "  Out[g.x * 1024 + i] = s; }\n");
    T.Dispatch(GROUPS);
    for (UINT g = 0; g < GROUPS; ++g)
        for (UINT i = 0; i < THREADS; ++i)
            for (UINT n = 0; n < 8; ++n)
                Expected[g * THREADS + i] += (8191 - (n * 1024 + i)) * (g + 1) * (n + 1);
    T.ExpectWords("32 KB of group shared memory", Out, Expected, GROUPS * THREADS);
}

/* --------------------------------------------------------------- atomics -- */

enum Target { TARGET_RAW, TARGET_STRUCTURED, TARGET_TYPED, TARGET_TEXTURE, TARGET_SHARED };

/* Each of 256 threads does every operation on its own word of B. The first pass drops the
 * old values, so that the compiler uses the instructions that do not return them. */
static const char AtomicsCs[] =
    "#if TARGET == 0\n"
    "RWByteAddressBuffer B : register(u1);\n"
    "#define OP(name, n, v, o) B.Interlocked##name((n) * 4, (T)(v), o)\n"
    "#define SWAP(n, c, v, o) B.InterlockedCompareExchange((n) * 4, (T)(c), (T)(v), o)\n"
    "#else\n"
    "#if TARGET == 1\nRWStructuredBuffer<T> B : register(u1);\n#define AT(n) B[n]\n"
    "#elif TARGET == 2\nRWBuffer<T> B : register(u1);\n#define AT(n) B[n]\n"
    "#elif TARGET == 3\nRWTexture2D<T> B : register(u1);\n#define AT(n) B[uint2((n) & 3, (n) >> 2)]\n"
    "#else\nRWStructuredBuffer<T> B : register(u1); groupshared T G[8];\n#define AT(n) G[n]\n#endif\n"
    "#define OP(name, n, v, o) Interlocked##name(AT(n), (T)(v), o)\n"
    "#define SWAP(n, c, v, o) InterlockedCompareExchange(AT(n), (T)(c), (T)(v), o)\n"
    "#endif\n"
    "RWStructuredBuffer<uint4> Out : register(u0);\n"
    "[numthreads(256, 1, 1)] void main(uint i : SV_GroupIndex) {\n"
    "#if TARGET == 4\n"
    "  if (i < 8) G[i] = B[i];\n"
    "  GroupMemoryBarrierWithGroupSync();\n"
    "#endif\n"
    "  T o0 = 0, o1 = 0, o2 = 0, o3 = 0, o4 = 0, o5 = 0, o6 = 0, o7 = 0; uint x = i == 5 ? 0x0f0f0f0f : i == 77 ? 0x00ff00ff : 0;\n"
    "  OP(Add, 0, 1, o0); OP(And, 1, ~(1u << (i & 15)), o1); OP(Or, 2, 256u << (i & 15), o2); OP(Xor, 3, x, o3);\n"
    "  OP(Min, 4, (int)i - 100, o4); OP(Max, 5, (int)i - 100, o5);\n"
    "  OP(Exchange, 6, i + 1000, o6); SWAP(7, 0, i + 1, o7);\n"
    "#if RETURN\n"
    "  Out[i] = uint4(o0, o6, o7, 0); Out[256 + i] = uint4(o1, o2, o3, 0); Out[512 + i] = uint4(o4, o5, 0, 0);\n"
    "#endif\n"
    "#if TARGET == 4\n"
    "  GroupMemoryBarrierWithGroupSync();\n"
    "  if (i < 8) B[i] = G[i];\n"
    "#endif\n"
    "}\n";

static void Atomics(Test &T, Target Target, bool Signed, bool Return)
{
    enum { THREADS = 256 };
    static const UINT Initial[8] = {0, ~0U, 0, 0x5a5a5a5a, 1000, 5, 7, 0};
    const char Kind[2] = {(char)('0' + Target), 0};
    const D3D_SHADER_MACRO Macros[] =
    {
        {"TARGET", Kind}, {"T", Signed ? "int" : "uint"}, {"RETURN", Return ? "1" : "0"}, {NULL, NULL}
    };
    const DXGI_FORMAT Format = Signed ? DXGI_FORMAT_R32_SINT : DXGI_FORMAT_R32_UINT;
    const UINT Expected[6] =
    {
        THREADS, 0xffff0000, 0x00ffff00, 0x5a5a5a5a ^ 0x0f0f0f0f ^ 0x00ff00ff,
        Signed ? (UINT)-100 : 0, Signed ? 155 : ~0U
    };
    static const char *const Names[] = {"Add", "And", "Or", "Xor", "Min", "Max"};
    const char *Sign = Signed ? "int" : "uint";
    ID3D11Buffer *Buffer = NULL, *Out = Output(T, 0, 3 * THREADS, 16);
    ID3D11Texture2D *Texture = NULL;
    ID3D11UnorderedAccessView *View = NULL;
    const UINT *Got, *Old;

    if (Target == TARGET_TEXTURE)
    {
        Texture = T.Texture(Format, 4, 2, 1, D3D11_BIND_UNORDERED_ACCESS, Initial, 16);
        View = T.Uav(Texture);
    }
    else if (Target == TARGET_RAW)
    {
        Buffer = Raw(T, D3D11_BIND_UNORDERED_ACCESS, Initial, sizeof(Initial));
        View = BufferUav(T, Buffer, DXGI_FORMAT_R32_TYPELESS, 0, 8, D3D11_BUFFER_UAV_FLAG_RAW);
    }
    else if (Target == TARGET_TYPED)
    {
        Buffer = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Initial, sizeof(Initial));
        View = T.BufferUav(Buffer, Format, 8);
    }
    else
    {
        Buffer = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Initial, 8, 4);
        View = T.Uav(Buffer);
    }
    T.CsUav(1, View);
    T.Cs(AtomicsCs, Macros);
    T.Dispatch(1);
    Got = Texture ? (const UINT *)T.ReadTexels(Texture, 0, 4, 2, 1, 4) : T.ReadBuffer(Buffer, sizeof(Initial));
    Old = T.ReadBuffer(Out, 3 * THREADS * 16);
    if (T.Bad())
        return;
    for (UINT i = 0; i < ARRAYSIZE(Expected); ++i)
        if (Got[i] != Expected[i])
        {
            T.Fail("%s Interlocked%s%s: got %08x, expected %08x", Sign, Names[i], Return ? " with old value" : "",
                   Got[i], Expected[i]);
            return;
        }
    if (Got[6] - 1000 >= THREADS || Got[7] - 1 >= THREADS)
    {
        T.Fail("%s InterlockedExchange left %08x and InterlockedCompareExchange %08x%s", Sign, Got[6], Got[7],
               Return ? " with old value" : "");
        return;
    }
    if (!Return)
        return;
    ExpectPermutation(T, "old values of InterlockedAdd", Old, 4, 0, THREADS);
    /* The old values and the final one are the initial 7 and what all threads wrote. */
    UINT *Exchanged = (UINT *)T.Memory((THREADS + 1) * 4), Winners = 0;
    for (UINT i = 0; i <= THREADS; ++i)
    {
        UINT Value = i < THREADS ? Old[i * 4 + 1] : Got[6];
        Exchanged[i] = Value == 7 ? 1000 + THREADS : Value;
    }
    ExpectPermutation(T, "values of InterlockedExchange", Exchanged, 1, 1000, THREADS + 1);
    for (UINT i = 0; i < THREADS; ++i)
    {
        const UINT Value = Old[i * 4 + 2];
        Winners += Value == 0;
        if (Value == 0 ? Got[7] != i + 1 : Value != Got[7])
            T.Fail("%s InterlockedCompareExchange: thread %u got %08x, the word is %08x", Sign, i, Value, Got[7]);
    }
    if (Winners != 1)
        T.Fail("%s InterlockedCompareExchange: %u threads won", Sign, Winners);
}

template <Target TARGET> static void AllAtomics(Test &T)
{
    for (UINT i = 0; i < 4 && !T.Bad(); ++i)
        Atomics(T, TARGET, (i & 1) != 0, (i & 2) != 0);
}

/* 64 groups hit the same few words. */
static void AtomicsManyGroups(Test &T)
{
    enum { WORDS = 7, GROUPS = 64, THREADS = 64 };
    static const UINT Zeros[WORDS + 1] = {};
    UINT Expected[WORDS + 1] = {};
    ID3D11Buffer *Buffer = Raw(T, D3D11_BIND_UNORDERED_ACCESS, Zeros, sizeof(Zeros));

    T.CsUav(0, BufferUav(T, Buffer, DXGI_FORMAT_R32_TYPELESS, 0, WORDS + 1, D3D11_BUFFER_UAV_FLAG_RAW));
    T.Cs("RWByteAddressBuffer B : register(u0);\n"
         "[numthreads(64, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  B.InterlockedAdd(d.x % 7 * 4, d.x); B.InterlockedAdd(28, 1); }\n");
    T.Dispatch(GROUPS);
    for (UINT i = 0; i < GROUPS * THREADS; ++i)
    {
        Expected[i % WORDS] += i;
        ++Expected[WORDS];
    }
    T.ExpectWords("sums of 4096 threads", Buffer, Expected, WORDS + 1);
}

/* -------------------------------------------------------------- counters -- */

static ID3D11UnorderedAccessView *CounterUav(Test &T, ID3D11Buffer *Buffer, UINT Count, UINT Flag)
{
    return BufferUav(T, Buffer, DXGI_FORMAT_UNKNOWN, 0, Count, Flag);
}

/* CopyStructureCount of both views, then both numbers. */
static void ExpectCounts(Test &T, const char *What, ID3D11UnorderedAccessView *A, ID3D11UnorderedAccessView *B,
                         UINT CountA, UINT CountB)
{
    const UINT Expected[4] = {FILL, CountA, CountB, FILL};
    ID3D11Buffer *Counts = T.FilledBuffer(D3D11_BIND_VERTEX_BUFFER, sizeof(Expected));

    if (T.Bad())
        return;
    T.Ctx->CopyStructureCount(Counts, 4, A);
    T.Ctx->CopyStructureCount(Counts, 8, B);
    T.ExpectWords(What, Counts, Expected, ARRAYSIZE(Expected));
}

/* Counters of u1 and u3, up and down again. */
static void Counters(Test &T)
{
    enum { THREADS = 192 };
    static const char Source[] =
        "RWStructuredBuffer<uint> A : register(u1); RWStructuredBuffer<uint> B : register(u3);\n"
        "RWStructuredBuffer<uint2> Out : register(u0);\n"
        "[numthreads(64, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
        "  uint2 v; v.x = A.IncrementCounter(); v.y = B.OPERATION(); Out[d.x] = v; }\n";
    static const D3D_SHADER_MACRO Up[] = {{"OPERATION", "IncrementCounter"}, {NULL, NULL}};
    static const D3D_SHADER_MACRO Down[] = {{"OPERATION", "DecrementCounter"}, {NULL, NULL}};
    UINT Zeros[4] = {};
    ID3D11Buffer *A = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Zeros, 4, 4);
    ID3D11Buffer *B = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Zeros, 4, 4);
    ID3D11UnorderedAccessView *ViewA = CounterUav(T, A, 4, D3D11_BUFFER_UAV_FLAG_COUNTER);
    ID3D11UnorderedAccessView *ViewB = CounterUav(T, B, 4, D3D11_BUFFER_UAV_FLAG_COUNTER);
    ID3D11Buffer *Out = Output(T, 0, THREADS, 8);
    const UINT *Got;

    T.CsUav(1, ViewA, 10);
    T.CsUav(3, ViewB, 1000);
    T.Cs(Source, Up);
    T.Dispatch(THREADS / 64);
    if ((Got = T.ReadBuffer(Out, THREADS * 8)) != NULL)
    {
        ExpectPermutation(T, "IncrementCounter of u1", Got, 2, 10, THREADS);
        ExpectPermutation(T, "IncrementCounter of u3", Got + 1, 2, 1000, THREADS);
    }
    ExpectCounts(T, "counters after IncrementCounter", ViewA, ViewB, 10 + THREADS, 1000 + THREADS);

    /* Binding the views again with -1 keeps the counters. */
    T.CsUav(1, ViewA);
    T.CsUav(3, ViewB);
    T.Cs(Source, Down);
    T.Dispatch(THREADS / 64);
    if ((Got = T.ReadBuffer(Out, THREADS * 8)) != NULL)
    {
        ExpectPermutation(T, "second IncrementCounter of u1", Got, 2, 10 + THREADS, THREADS);
        ExpectPermutation(T, "DecrementCounter of u3", Got + 1, 2, 1000, THREADS);
    }
    ExpectCounts(T, "counters after DecrementCounter", ViewA, ViewB, 10 + 2 * THREADS, 1000);
}

/* 128 of 256 threads append behind three old elements; another shader consumes the last 64. */
static void AppendConsume(Test &T)
{
    enum { COUNT = 256, OLD = 3, NEW = 128, TAKEN = 64 };
    UINT *Initial = Filled(T, COUNT * 2);
    ID3D11Buffer *List = Structured(T, D3D11_BIND_UNORDERED_ACCESS, Initial, COUNT, 8);
    ID3D11UnorderedAccessView *View = CounterUav(T, List, COUNT, D3D11_BUFFER_UAV_FLAG_APPEND);
    const UINT *Got, *Taken;

    T.CsUav(1, View, OLD);
    T.Cs("AppendStructuredBuffer<uint2> List : register(u1);\n"
         "[numthreads(64, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  if (d.x & 1) List.Append(uint2(d.x >> 1, ~(d.x >> 1))); }\n");
    T.Dispatch(4);
    ExpectCounts(T, "count after Append", View, View, OLD + NEW, OLD + NEW);
    Got = T.ReadBuffer(List, COUNT * 8);
    if (T.Bad())
        return;
    ExpectPermutation(T, "appended elements", Got + 2 * OLD, 2, 0, NEW);
    for (UINT i = 0; i < COUNT; ++i)
    {
        const bool Written = i >= OLD && i < OLD + NEW;
        if (Got[2 * i + 1] != (Written ? ~Got[2 * i] : FILL))
            T.Fail("element %u after Append: %08x %08x", i, Got[2 * i], Got[2 * i + 1]);
    }

    ID3D11Buffer *Out = Output(T, 0, TAKEN, 8);
    T.CsUav(1, View);
    T.Cs("ConsumeStructuredBuffer<uint2> List : register(u1); RWStructuredBuffer<uint2> Out : register(u0);\n"
         "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) { Out[i] = List.Consume(); }\n");
    T.Dispatch(1);
    ExpectCounts(T, "count after Consume", View, View, OLD + NEW - TAKEN, OLD + NEW - TAKEN);
    Taken = T.ReadBuffer(Out, TAKEN * 8);
    if (T.Bad())
        return;
    /* Which element the threads got is open, but not that they got the last ones. */
    for (UINT i = 0; i < TAKEN; ++i)
    {
        UINT Found = 0;
        for (UINT k = 0; k < TAKEN; ++k)
            Found += Taken[2 * k] == Got[2 * (OLD + NEW - TAKEN + i)] && Taken[2 * k + 1] == ~Taken[2 * k];
        if (Found != 1)
            T.Fail("Consume returned element %u %u times", OLD + NEW - TAKEN + i, Found);
    }
}

/* The counter becomes the arguments of an indirect dispatch. */
static void CountToIndirect(Test &T)
{
    enum { COUNT = 64 };
    static const Grid G = {{8, 1, 1}, {21, 1, 1}};
    static const UINT Ones[4] = {1, 1, 1, 1};
    ID3D11Buffer *List = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, COUNT * 4,
                                        D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4);
    ID3D11UnorderedAccessView *View = CounterUav(T, List, COUNT, D3D11_BUFFER_UAV_FLAG_APPEND);
    ID3D11Buffer *Arguments = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Ones, sizeof(Ones),
                                       D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);

    T.CsUav(1, View, 0);
    T.Cs("AppendStructuredBuffer<uint> List : register(u1);\n"
         "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) { if (i % 3 == 1) List.Append(i); }\n");
    T.Dispatch(1);
    if (T.Bad())
        return;
    T.Ctx->CopyStructureCount(Arguments, 0, View);
    RunGrid(T, G, Arguments, 0);
}

/* ------------------------------------------------- inputs and pipelines -- */

/* Constant buffers, every kind of view, and a sampler of the compute stage. */
static void Inputs(Test &T)
{
    static const UINT ConstantsA[4] = {1, 2, 3, 4}, ConstantsB[8] = {0, 0, 0, 0, 50, 60, 70, 80};
    static const UINT Words[8] = {10, 11, 12, 13, 14, 15, 16, 17}, Colors[4] = {PIXEL(1, 2, 3, 4), PIXEL(5, 6, 7, 8),
        PIXEL(9, 10, 11, 12), PIXEL(13, 14, 15, 16)};
    static const UINT Expected[12] =
    {
        3, 80, 15, 14, 17, 13, 5 + 6 * 256, 9 + 10 * 256, 4, 8, 2 * 65536 + 2, 0
    };
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};
    ID3D11Buffer *RawBuffer = Raw(T, D3D11_BIND_SHADER_RESOURCE, Words, sizeof(Words));
    ID3D11Texture2D *Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 2, 1, D3D11_BIND_SHADER_RESOURCE, Colors, 8);
    ID3D11SamplerState *Sampler = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);

    Constants(T, 0, ConstantsA, 4);
    Constants(T, 13, ConstantsB, 8);
    T.CsSrv(0, T.BufferSrv(Words, sizeof(Words), DXGI_FORMAT_R32_UINT, 8));
    Desc.Format = DXGI_FORMAT_R32_TYPELESS;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    Desc.BufferEx.FirstElement = 4;
    Desc.BufferEx.NumElements = 4;
    Desc.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    T.CsSrv(1, T.Srv(RawBuffer, &Desc));
    T.CsSrv(2, T.Srv(Structured(T, D3D11_BIND_SHADER_RESOURCE, Words, 4, 8)));
    T.CsSrv(5, T.Srv(Texture));
    ID3D11Buffer *Out = Output(T, 0, ARRAYSIZE(Expected));
    T.Cs("cbuffer A : register(b0) { uint4 a; }; cbuffer B : register(b13) { uint4 b[2]; };\n"
         "Buffer<uint> Typed : register(t0); ByteAddressBuffer Raw : register(t1);\n"
         "StructuredBuffer<uint2> Struct : register(t2); Texture2D Tex : register(t5); SamplerState S : register(s3);\n"
         "RWStructuredBuffer<uint> Out : register(u0);\n"
         "uint Low(float4 c) { uint4 v = (uint4)(c * 255 + 0.5); return v.r + v.g * 256; }\n"
         "[numthreads(1, 1, 1)] void main() {\n"
         "  uint n, s, w, h; Out[0] = a.z; Out[1] = b[1].w; Out[2] = Typed[5]; Out[3] = Raw.Load(0); Out[4] = Raw.Load(12);\n"
         "  Out[5] = Struct[1].y; Out[6] = Low(Tex.Load(int3(1, 0, 0))); Out[7] = Low(Tex.SampleLevel(S, float2(0.25, 0.75), 0));\n"
         "  Struct.GetDimensions(n, s); Out[8] = n; Out[9] = s; Tex.GetDimensions(w, h); Out[10] = w * 65536 + h;\n"
         "  Out[11] = Typed[100]; }\n");
    if (T.Bad())
        return;
    T.Ctx->CSSetSamplers(3, 1, &Sampler);
    T.Dispatch(1);
    T.ExpectWords("inputs", Out, Expected, ARRAYSIZE(Expected));
}

/* Two buffers and two textures change places between read and write, 40 times. */
static void ReadAfterWrite(Test &T)
{
    enum { WORDS = 256, STEPS = 40 };
    UINT Expected[WORDS];
    ID3D11UnorderedAccessView *Uavs[2], *Images[2];
    ID3D11ShaderResourceView *Srvs[2], *Pictures[2];
    ID3D11Buffer *Buffers[2];
    ID3D11Texture2D *Textures[2];

    for (UINT i = 0; i < WORDS; ++i)
        Expected[i] = i;
    for (UINT i = 0; i < 2; ++i)
    {
        Buffers[i] = Structured(T, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, Expected, WORDS, 4);
        Textures[i] = T.Texture(DXGI_FORMAT_R32_UINT, 16, 16, 1,
                                D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, Expected, 64);
        Uavs[i] = T.Uav(Buffers[i]);
        Srvs[i] = T.Srv(Buffers[i]);
        Images[i] = T.Uav(Textures[i]);
        Pictures[i] = T.Srv(Textures[i]);
    }
    T.Cs("StructuredBuffer<uint> In : register(t0); Texture2D<uint> Picture : register(t1);\n"
         "RWStructuredBuffer<uint> Out : register(u0); RWTexture2D<uint> Image : register(u1);\n"
         "[numthreads(64, 1, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  uint i = d.x, n = (i + 1) & 255; Out[i] = Picture[uint2(n & 15, n >> 4)] * 3 + 1;\n"
         "  Image[uint2(i & 15, i >> 4)] = In[n] * 3 + 1; }\n");
    for (UINT Step = 0; Step < STEPS; ++Step)
    {
        UINT Next[WORDS];
        T.CsUav(0, NULL);
        T.CsUav(1, NULL);
        T.CsSrv(0, Srvs[Step & 1]);
        T.CsSrv(1, Pictures[Step & 1]);
        T.CsUav(0, Uavs[~Step & 1]);
        T.CsUav(1, Images[~Step & 1]);
        T.Dispatch(4);
        for (UINT i = 0; i < WORDS; ++i)
            Next[i] = Expected[(i + 1) % WORDS] * 3 + 1;
        memcpy(Expected, Next, sizeof(Next));
    }
    T.ExpectWords("buffer after 40 steps", Buffers[STEPS & 1], Expected, WORDS);
    ExpectTexels(T, "texture after 40 steps", Textures[STEPS & 1], 0, 16, 16, 1, 1, Expected);
}

/* A dispatch writes the vertices, the indices, a buffer and a texture that a draw uses. */
static void DispatchThenDraw(Test &T)
{
    static const UINT Zeros[64 * 6] = {};
    const UINT Stride = 4, Offset = 0;
    static const D3D11_INPUT_ELEMENT_DESC Element =
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    ID3D11Buffer *Vertices, *Indices, *Colors;
    ID3D11Texture2D *Texture;
    ID3DBlob *Code;

    T.Targets(32, 32);
    Vertices = Raw(T, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_VERTEX_BUFFER, Zeros, 64 * 4 * 4);
    Indices = Raw(T, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_INDEX_BUFFER, Zeros, 64 * 6 * 4);
    Colors = Structured(T, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, Zeros, 64, 4);
    Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, 8, 1, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE);
    T.CsUav(0, BufferUav(T, Vertices, DXGI_FORMAT_R32_TYPELESS, 0, 256, D3D11_BUFFER_UAV_FLAG_RAW));
    T.CsUav(1, BufferUav(T, Indices, DXGI_FORMAT_R32_TYPELESS, 0, 384, D3D11_BUFFER_UAV_FLAG_RAW));
    T.CsUav(2, T.Uav(Colors));
    T.CsUav(3, T.Uav(Texture));
    T.Cs("RWByteAddressBuffer Vertices : register(u0); RWByteAddressBuffer Indices : register(u1);\n"
         "RWStructuredBuffer<uint> Colors : register(u2); RWTexture2D<unorm float4> Texture : register(u3);\n"
         "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) {\n"
         "  Vertices.Store4(i * 16, i * 4 + uint4(0, 1, 2, 3)); Indices.Store4(i * 24, i * 4 + uint4(0, 1, 2, 2));\n"
         "  Indices.Store2(i * 24 + 16, i * 4 + uint2(1, 3)); Colors[i] = i * 4;\n"
         "  Texture[uint2(i & 7, i >> 3)] = float4(255 - i, i, 0, 255) / 255.0; }\n");
    T.Dispatch(1);
    for (UINT i = 0; i < 4; ++i)
        T.CsUav(i, NULL);

    Code = T.Compile("vs_5_0",
        "struct VO { float4 p : SV_Position; nointerpolation uint n : CELL; };\n"
        "VO main(uint id : ID) { VO o; uint n = id >> 2; o.n = n;\n"
        "  o.p = Corner(((n & 7) + (id & 1)) * 4, ((n >> 3) + (id >> 1 & 1)) * 4); return o; }\n");
    T.Vs(Code);
    T.Layout(&Element, 1, Code);
    T.Ps("StructuredBuffer<uint> Colors : register(t0); Texture2D Texture : register(t1);\n"
         "float4 main(float4 p : SV_Position, nointerpolation uint n : CELL) : SV_Target {\n"
         "  float4 c = Texture.Load(int3(n & 7, n >> 3, 0)); c.b = Colors[n] / 255.0; return c; }\n", "ps_5_0");
    ID3D11ShaderResourceView *Views[2] = {T.Srv(Colors), T.Srv(Texture)};
    if (T.Bad())
        return;
    T.Ctx->PSSetShaderResources(0, 2, Views);
    T.Ctx->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
    T.Ctx->IASetIndexBuffer(Indices, DXGI_FORMAT_R32_UINT, 0);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Ctx->DrawIndexed(64 * 6, 0, 0);

    Pixels Expected = T.Image();
    for (UINT n = 0; n < 64; ++n)
        Expected.Rect(n % 8 * 4, n / 8 * 4, 4, 4, PIXEL(255 - n, n, n * 4, 255));
    T.Expect(Expected);
}

/* A draw writes a target, a dispatch reads it, and a second draw sees no change of its state. */
static void DrawThenDispatch(Test &T)
{
    enum { SIZE = 32 };
    UINT Expected[SIZE * SIZE];
    ID3D11Texture2D *Texture;
    ID3D11RenderTargetView *Target;
    ID3D11ShaderResourceView *View;

    T.Targets(SIZE, SIZE);
    Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
    Target = T.Rtv(Texture);
    View = T.Srv(Texture);
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n");
    T.Ps("float4 main(float4 p : SV_Position) : SV_Target { return Color((uint)p.x, (uint)p.y, 7, 255); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &Target, NULL);
    T.Draw(3);
    Target = T.TargetView(0);
    T.Ctx->OMSetRenderTargets(1, &Target, NULL);
    ID3D11Buffer *Out = Output(T, 0, SIZE * SIZE);
    T.CsSrv(0, View);
    T.Cs("Texture2D In : register(t0); RWStructuredBuffer<uint> Out : register(u0);\n"
         "[numthreads(8, 8, 1)] void main(uint3 d : SV_DispatchThreadID) {\n"
         "  uint4 c = (uint4)(In[d.xy] * 255 + 0.5); Out[d.y * 32 + d.x] = c.r | c.g << 8 | c.b << 16 | c.a << 24; }\n");
    T.Dispatch(SIZE / 8, SIZE / 8);
    T.Draw(3);
    Pixels Image = T.Image();
    for (UINT i = 0; i < SIZE * SIZE; ++i)
        Image.Data[i] = Expected[i] = PIXEL(i % SIZE, i / SIZE, 7, 255);
    T.ExpectWords("target read by the dispatch", Out, Expected, SIZE * SIZE);
    T.Expect(Image);
}

/* Integer instructions that shader model 5 adds, and conversions to 16-bit floats. */
static void Instructions(Test &T)
{
    static const UINT Input[4] = {0x00f0a001, 0xffff8000, 12, 0x3fc00000};
    static const UINT Expected[12] =
    {
        9, 23, 0, 0x80050f00, 14, 0x00a, (UINT)-1, 0x3e00, 0x3fc00000, 0x00f00c01, 0x00f0a00d, 1
    };

    Constants(T, 0, Input, 4);
    ID3D11Buffer *Out = Output(T, 0, ARRAYSIZE(Expected));
    T.Cs("cbuffer C : register(b0) { uint4 v; };\n"
         "RWStructuredBuffer<uint> Out : register(u0);\n"
         "[numthreads(1, 1, 1)] void main() {\n"
         "  Out[0] = countbits(v.x) + 2; Out[1] = firstbithigh(v.x); Out[2] = firstbitlow(v.x);\n"
         "  Out[3] = reversebits(v.x); Out[4] = firstbithigh((int)v.y);\n"
         "  Out[5] = (v.x >> 12) & 15; Out[6] = (uint)((int)(v.y << 16) >> 31);\n"
         "  Out[7] = f32tof16(asfloat(v.w)); Out[8] = asuint(f16tof32(0x3e00 + (v.z - 12)));\n"
         "  Out[9] = (v.x & ~0xff00u) | (v.z << 8 & 0xff00); Out[10] = v.x + v.z;\n"
         "  Out[11] = (uint)(rcp(asfloat(v.w)) * 1.5 + 0.25); }\n");
    T.Dispatch(1);
    T.ExpectWords("instructions", Out, Expected, ARRAYSIZE(Expected));
}

/* 200 registers in small groups, and in one that must fit in the ring as a whole. */
static void Scratch(Test &T)
{
    static const struct { const char *Size, *Count; UINT Threads, Groups; } Sizes[] =
        {{"8, 8, 1", "64", 64, 64}, {"1024, 1, 1", "1024", 1024, 6}};

    for (UINT s = 0; s < ARRAYSIZE(Sizes) && !T.Bad(); ++s)
    {
        const UINT Total = Sizes[s].Threads * Sizes[s].Groups;
        const D3D_SHADER_MACRO Macros[] = {{"SIZE", Sizes[s].Size}, {"THREADS", Sizes[s].Count}, {NULL, NULL}};
        ID3D11Buffer *Out = Output(T, 0, Total);
        UINT *Expected = Filled(T, Total);

        T.Cs(ManySource(T, 800,
             "RWStructuredBuffer<uint> Out : register(u0);\n"
             "groupshared uint Values[1024];\n"
             "[numthreads(SIZE)] void main(uint3 g : SV_GroupID, uint i : SV_GroupIndex) {\n"
             "  Values[i] = Many(g.x * THREADS + i + 1); GroupMemoryBarrierWithGroupSync();\n"
             "  Out[g.x * THREADS + i] = Values[THREADS - 1 - i]; }\n"), Macros);
        T.Dispatch(Sizes[s].Groups);
        for (UINT n = 0; n < Total; ++n)
            Expected[n] = Many((n / Sizes[s].Threads + 1) * Sizes[s].Threads - n % Sizes[s].Threads, 800);
        T.ExpectWords(Sizes[s].Size, Out, Expected, Total);
    }
}

const Case ComputeCases[] =
{
    {"cs_dispatch", CS, Dispatch, "thread and group numbers of several group sizes"},
    {"cs_large_groups", CS, LargeGroups, "same, up to 1024 threads per group"},
    {"cs_dispatch_indirect", CS, DispatchIndirect, "arguments from a buffer at three offsets, one without groups"},
    {"cs_dispatch_indirect_uav", CS, DispatchIndirectFromCs, "same, arguments written by another dispatch"},
    {"cs_many_dispatches", CS, ManyDispatches, "500 dispatches with new constants on one buffer"},
    {"cs_instructions", CS, Instructions, "bit and conversion instructions of shader model 5"},
    {"cs_inputs", CS, Inputs, "constant buffers, typed, raw, structured and texture views, sampler"},
    {"cs_uav_typed_buffer", CS, TypedBuffers, "RWBuffer of seven formats, view with an offset, writes behind it"},
    {"cs_uav_raw_buffer", CS, RawBuffer, "RWByteAddressBuffer, one to four words"},
    {"cs_uav_structured_buffer", CS, StructuredBuffer, "RWStructuredBuffer of 28-byte elements"},
    {"cs_uav_texture1d", CS, Texture1d, "RWTexture1D and RWTexture1DArray"},
    {"cs_uav_texture2d", CS, Texture2d, "RWTexture2D of four formats"},
    {"cs_uav_texture2d_views", CS, Texture2dViews, "views of some slices and of single mips"},
    {"cs_uav_texture3d", CS, Texture3d, "RWTexture3D"},
    {"cs_uav_texture3d_slices", CS, Texture3dSlices, "same, view of depth slices 3 to 7"},
    {"cs_uav_eight", CS, EightUavs, "eight UAVs in one shader"},
    {"cs_uav_clear", CS, Clears, "ClearUnorderedAccessViewUint and Float"},
    {"cs_tgsm", CS, SharedMemory, "group shared memory, arrays and structures, with barriers"},
    {"cs_tgsm_32k", CS, SharedMemoryFull, "all 32 KB with 1024 threads"},
    {"cs_atomics_raw", CS, AllAtomics<TARGET_RAW>, "all Interlocked functions on RWByteAddressBuffer"},
    {"cs_atomics_structured", CS, AllAtomics<TARGET_STRUCTURED>, "same on RWStructuredBuffer"},
    {"cs_atomics_typed", CS, AllAtomics<TARGET_TYPED>, "same on RWBuffer"},
    {"cs_atomics_texture", CS, AllAtomics<TARGET_TEXTURE>, "same on RWTexture2D"},
    {"cs_atomics_tgsm", CS, AllAtomics<TARGET_SHARED>, "same on group shared memory"},
    {"cs_atomics_groups", CS, AtomicsManyGroups, "4096 threads add to the same words"},
    {"cs_counters", CS, Counters, "IncrementCounter, DecrementCounter, CopyStructureCount, two counters"},
    {"cs_append_consume", CS, AppendConsume, "append and consume with initial counts"},
    {"cs_count_indirect", CS, CountToIndirect, "a counter becomes the arguments of an indirect dispatch"},
    {"cs_read_after_write", CS, ReadAfterWrite, "40 dispatches read what the last one wrote"},
    {"cs_then_draw", CS, DispatchThenDraw, "a draw takes vertices, indices, buffer and texture from a dispatch"},
    {"cs_after_draw", CS, DrawThenDispatch, "a dispatch reads a render target between two draws"},
    {"cs_scratch", CS | GATE_SCRATCH, Scratch, "200 registers per thread, groups of 64 and 1024 threads"},
};
const UINT ComputeCaseCount = ARRAYSIZE(ComputeCases);
