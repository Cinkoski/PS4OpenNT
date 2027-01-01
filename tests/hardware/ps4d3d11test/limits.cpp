/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shaders with many registers, large arrays and deep flow control
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Feature level 10_0 allows 4096 registers, 64 nested blocks and 4096 constants in the
 * code. The GPU has 256 registers. The driver keeps the others in a scratch buffer, of
 * which every wave of 64 threads has its own part, and only these cases use it.
 *
 * Every pixel shows a number that depends on all values which its thread has computed.
 */
#include "test.h"
#include <math.h>

/* ---------------------------------------------------------- calculations -- */

static UINT Step(UINT v, UINT i) { return v * 1664525 + i + 1013904223; }
static UINT Mix(UINT r, UINT v) { return (r ^ v) * 16777619; }
static UINT Bytes(UINT v) { return v ^ v >> 7; }

static const char Library[] =
    "uint Step(uint v, uint i) { return v * 1664525 + i + 1013904223; }\n"
    "uint Mix(uint r, uint v) { return (r ^ v) * 16777619; }\n"
    "float4 Show(uint v) { v ^= v >> 7; return Color(v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24); }\n"
    /* COUNT values, which are all in use when the last one is known. */
    "uint Many(uint seed) {\n"
    "  uint v[COUNT], r = 0, i; v[0] = Step(seed, 0);\n"
    "  [unroll] for (i = 1; i < COUNT; ++i) v[i] = Step(v[i - 1], i);\n"
    "  [unroll] for (i = 0; i < COUNT; ++i) r = Mix(r, v[COUNT - 1 - i]);\n"
    "  return r; }\n"
    /* Elements of an array in an order that depends on the thread. */
    "uint Array(uint seed) {\n"
    "  uint4 a[COUNT]; uint v = seed, r = 0, i;\n"
    "  [loop] for (i = 0; i < COUNT; ++i) { v = Step(v, i); a[i] = uint4(v, v >> 3, v ^ i, i); }\n"
    "  [loop] for (i = 0; i < 40; ++i) {\n"
    "    uint4 e = a[(r ^ seed) % COUNT]; r = Mix(Mix(Mix(Mix(r, e.x), e.y), e.z), e.w); }\n"
    "  return r; }\n";

UINT Many(UINT Seed, UINT Count)
{
    UINT *v = (UINT *)malloc(Count * sizeof(UINT)), r = 0;

    v[0] = Step(Seed, 0);
    for (UINT i = 1; i < Count; ++i)
        v[i] = Step(v[i - 1], i);
    for (UINT i = 0; i < Count; ++i)
        r = Mix(r, v[Count - 1 - i]);
    free(v);
    return r;
}

/* Tail behind the functions above. */
char *ManySource(Test &T, UINT Count, const char *Tail)
{
    char *Text = (char *)T.Memory(sizeof(Library) + strlen(Tail) + 64);

    sprintf(Text, "#define COUNT %u\n%s%s", Count, Library, Tail);
    return Text;
}

UINT Array(UINT Seed, UINT Count)
{
    UINT (*a)[4] = (UINT (*)[4])malloc(Count * sizeof(*a)), v = Seed, r = 0;

    for (UINT i = 0; i < Count; ++i)
    {
        v = Step(v, i);
        a[i][0] = v;
        a[i][1] = v >> 3;
        a[i][2] = v ^ i;
        a[i][3] = i;
    }
    for (UINT i = 0; i < 40; ++i)
    {
        const UINT *e = a[(r ^ Seed) % Count];
        r = Mix(Mix(Mix(Mix(r, e[0]), e[1]), e[2]), e[3]);
    }
    free(a);
    return r;
}

/* --------------------------------------------------------------- shaders -- */

/* One triangle over the whole target. */
static void Cover(Test &T)
{
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position {\n"
         "  return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.5, 1); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

/* Function(n) in pixel n - 1. */
static void PixelCase(Test &T, UINT Size, const char *Source, UINT (*Function)(UINT, UINT), UINT Count)
{
    char *Text = (char *)T.Memory(strlen(Source) + 256);

    T.Targets(Size, Size);
    sprintf(Text, "%s"
            "float4 main(float4 p : SV_Position) : SV_Target {\n"
            "  return Show(Run((uint)p.y * (uint)W + (uint)p.x + 1)); }\n", Source);
    Cover(T);
    T.Ps(Text);
    T.Draw(3);
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT i = 0; i < Size * Size; ++i)
        Expected.Data[i] = Bytes(Function(i + 1, Count));
    T.Expect(Expected);
}

#define RUN(Function) "uint Run(uint n) { return " Function "(n); }\n"

static void Temps(Test &T) { PixelCase(T, 32, ManySource(T, 216, RUN("Many")), Many, 216); }
static void PsTemps(Test &T) { PixelCase(T, 32, ManySource(T, 800, RUN("Many")), Many, 800); }
/* 4096 waves, of which 576 at most run at once. */
static void PsWaves(Test &T) { PixelCase(T, 512, ManySource(T, 400, RUN("Many")), Many, 400); }
static void PsArray(Test &T) { PixelCase(T, 32, ManySource(T, 300, RUN("Array")), Array, 300); }
static void PsLargeArray(Test &T) { PixelCase(T, 32, ManySource(T, 4000, RUN("Array")), Array, 4000); }

/* ---------------------------------------------------------- other stages -- */

static const char ValueVs[] =
    "float4 main(uint n : ID) : SV_Position {\n"
    "  n -= 1; return Center(n % (uint)W, n / (uint)W); }\n";
static const char ShowVs[] =
    "GO main(uint n : ID) {\n"
    "  GO o; o.p = Center((n - 1) % (uint)W, (n - 1) / (uint)W); o.c = Show(Many(n)); return o; }\n";
static const char ShowPs[] =
    "float4 main(float4 p : SV_Position) : SV_Target {\n"
    "  return Show(Many((uint)p.y * (uint)W + (uint)p.x + 1)); }\n";

/* Point i has the number i + 1. Returns that number. */
static const UINT *Points(Test &T, ID3DBlob *Code, UINT Count)
{
    UINT *Values = (UINT *)T.Memory(Count * sizeof(UINT));

    for (UINT i = 0; i < Count; ++i)
        Values[i] = i + 1;
    T.Ids(Code, Values, Count);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    return Values;
}

static void ExpectMany(Test &T, UINT Count)
{
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT i = 0; i < T.W * T.H; ++i)
        Expected.Data[i] = Bytes(Many(i + 1, Count));
    T.Expect(Expected);
}

static void VsTemps(Test &T)
{
    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", ManySource(T, 800, ShowVs));
    T.Vs(Code);
    Points(T, Code, 1024);
    T.Ps(PsColor);
    T.Draw(1024);
    ExpectMany(T, 800);
}

static void GsTemps(Test &T)
{
    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", VsId);
    T.Vs(Code);
    Points(T, Code, 1024);
    T.Gs(ManySource(T, 800,
         "struct VO { uint id : ID; };\n"
         "[maxvertexcount(1)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o; uint n = v[0].id - 1; o.p = Center(n % (uint)W, n / (uint)W); o.c = Show(Many(n + 1)); s.Append(o); }\n"));
    T.Ps(PsColor);
    T.Draw(1024);
    ExpectMany(T, 800);
}

/* Six vertices of 15 vectors: more than the registers can hold at once. */
static void GsInputs(Test &T)
{
    const UINT Vectors = 15, Primitives = 128;

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", ManySource(T, 60,
        "struct VO { uint4 v[15] : V; uint id : ID; };\n"
        "VO main(uint id : ID) {\n"
        "  VO o; uint x = id; o.id = id;\n"
        "  [unroll] for (uint i = 0; i < 60; ++i) { x = Step(x, i); o.v[i / 4][i % 4] = x; }\n"
        "  return o; }\n"));
    T.Vs(Code);
    Points(T, Code, Primitives * 6);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ);
    T.Gs(ManySource(T, 60,
         "struct VO { uint4 v[15] : V; uint id : ID; };\n"
         "[maxvertexcount(1)]\n"
         "void main(triangleadj VO v[6], inout PointStream<GO> s) {\n"
         "  GO o; uint n = v[0].id / 6, r = 0;\n"
         "  [unroll] for (uint i = 0; i < 360; ++i) r = Mix(r, v[i % 6].v[i / 24][i / 6 % 4]);\n"
         "  [unroll] for (uint k = 0; k < 6; ++k) r = Mix(r, v[(k + n) % 6].v[(k + n) % 15].y);\n"
         "  o.p = Center(n % (uint)W, n / (uint)W); o.c = Show(r); s.Append(o); }\n"));
    T.Ps(PsColor);
    T.Draw(Primitives * 6);
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT n = 0; n < Primitives; ++n)
    {
        UINT v[6][Vectors * 4], r = 0;

        for (UINT k = 0; k < 6; ++k)
            for (UINT i = 0, x = n * 6 + k + 1; i < Vectors * 4; ++i)
                v[k][i] = x = Step(x, i);
        for (UINT i = 0; i < 360; ++i)
            r = Mix(r, v[i % 6][i / 6]);
        for (UINT k = 0; k < 6; ++k)
            r = Mix(r, v[(k + n) % 6][(k + n) % Vectors * 4 + 1]);
        Expected.Data[n] = Bytes(r);
    }
    T.Expect(Expected);
}

/* Draws with a small and a large part per wave, and without, on one command buffer. */
static void MixedDraws(Test &T)
{
    static const UINT Counts[4] = {8, 400, 1000, 8};
    ID3D11VertexShader *Vs[4] = {};
    ID3D11PixelShader *Ps[4] = {};

    T.Targets(32, 32);
    for (UINT i = 0; i < 4; ++i)
    {
        const bool InPs = i >= 2;
        ID3DBlob *Code = T.Compile("vs_4_0", InPs ? ValueVs : ManySource(T, Counts[i], ShowVs));

        Vs[i] = T.Vs(Code);
        Ps[i] = T.Ps(InPs ? ManySource(T, Counts[i], ShowPs) : PsColor);
        if (i == 0)
            Points(T, Code, 1024);
    }
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT y = 0; y < 32; ++y)
    {
        const UINT i = (y + y / 8) % 4;

        T.Ctx->VSSetShader(Vs[i], NULL, 0);
        T.Ctx->PSSetShader(Ps[i], NULL, 0);
        T.Draw(32, y * 32);
        for (UINT x = 0; x < 32; ++x)
            Expected.At(x, y) = Bytes(Many(y * 32 + x + 1, Counts[i]));
    }
    T.Expect(Expected);
}

/* --------------------------------------------- flow control, constants -- */

enum { BLOCKS = 60 };

static bool IsLoop(UINT Level) { return Level % 20 == 19; }

static UINT Nested(UINT v, UINT Level)
{
    if (Level == BLOCKS)
        return Step(v, Level);
    if (IsLoop(Level))
    {
        for (UINT i = 0; i < 2; ++i)
        {
            v = Nested(Step(v, i), Level + 1);
            if (v % 5 == 0)
                break;
        }
        return v;
    }
    if ((v >> 9) % 40 != 0)
        return Mix(Nested(Step(v, Level), Level + 1), Level);
    return Mix(v, Level + 100);
}

static UINT NestedValue(UINT v, UINT) { return Nested(v, 0); }

/* 57 conditions and 3 loops, each within the one before. */
static void NestedBlocks(Test &T)
{
    char *Text = (char *)T.Memory(BLOCKS * 256 + 512), *Out = Text;

    Out += sprintf(Out, "uint Run(uint v) {\n");
    for (UINT i = 0; i < BLOCKS; ++i)
    {
        if (IsLoop(i))
            Out += sprintf(Out, "[loop] for (uint i%u = 0; i%u < 2; ++i%u) { v = Step(v, i%u);\n", i, i, i, i);
        else
            Out += sprintf(Out, "[branch] if ((v >> 9) %% 40 != 0) { v = Step(v, %u);\n", i);
    }
    Out += sprintf(Out, "v = Step(v, %u);\n", BLOCKS);
    for (UINT i = BLOCKS; i-- > 0;)
    {
        if (IsLoop(i))
            Out += sprintf(Out, "if (v %% 5 == 0) break; }\n");
        else
            Out += sprintf(Out, "v = Mix(v, %u); } else v = Mix(v, %u);\n", i, i + 100);
    }
    sprintf(Out, "return v; }\n");
    PixelCase(T, 64, ManySource(T, 1, Text), NestedValue, 0);
}

enum { CONSTANTS = 1500 };

static UINT TableValue(UINT v, UINT)
{
    for (UINT i = 0; i < 16; ++i)
    {
        const UINT Element = v % CONSTANTS;
        v = Mix(Mix(v, Step(Element, 1)), Element ^ i);
    }
    return v;
}

static void ConstantTable(Test &T)
{
    char *Text = (char *)T.Memory(CONSTANTS * 40 + 512), *Out = Text;

    Out += sprintf(Out, "static const uint4 Table[%u] = {\n", CONSTANTS);
    for (UINT i = 0; i < CONSTANTS; ++i)
        Out += sprintf(Out, "{%u, %u, 0, 1},\n", i, Step(i, 1));
    sprintf(Out, "};\nuint Run(uint v) {\n"
            "  [loop] for (uint i = 0; i < 16; ++i) { uint4 e = Table[v %% %u]; v = Mix(Mix(v, e.y), e.x ^ i); }\n"
            "  return v; }\n", CONSTANTS);
    PixelCase(T, 32, ManySource(T, 1, Text), TableValue, 0);
}

/* ------------------------------------------------------------- angles -- */

/* The GPU takes angles in turns and returns 0 and 1 beyond 256 turns, about 1608 radians. */
static void LargeAngles(Test &T)
{
    static const float Turns[8] = {0, 1, 200, 255, 257, 300, 1000, 4000};
    float Angles[16][4] = {};

    /* One radian past whole turns, where neither result is close to 0 or 1. */
    for (UINT i = 0; i < ARRAYSIZE(Angles); ++i)
        Angles[i][0] = (i & 1 ? -1.0f : 1.0f) * (Turns[i / 2] * 6.283185307f + 1.0f);
    T.Targets(ARRAYSIZE(Angles), 2);
    T.Vs("cbuffer Angles : register(b0) { float4 angles[16]; };\n"
         "struct VO { float4 p : SV_Position; nointerpolation float4 c : COLOR; };\n"
         "VO main(uint i : SV_VertexID) {\n"
         "  VO o; float a = angles[i % 16].x, s, c; sincos(a, s, c);\n"
         "  o.p = Center(i % 16, i / 16); o.c = float4(s, c, sin(a), cos(a)) * 0.5 + 0.5; return o; }\n");
    T.Ps("cbuffer Angles : register(b0) { float4 angles[16]; };\n"
         "float4 main(float4 p : SV_Position, nointerpolation float4 v : COLOR) : SV_Target {\n"
         "  float a = angles[(uint)p.x].x, s, c; sincos(a, s, c);\n"
         "  return p.y < 1 ? v : float4(s, c, sin(a), cos(a)) * 0.5 + 0.5; }\n");
    ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Angles, sizeof(Angles));
    if (T.Bad())
        return;
    T.Ctx->VSSetConstantBuffers(0, 1, &Constants);
    T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(32);
    Pixels Got = T.ReadTexture(T.Target(0));
    for (UINT i = 0; i < 32 && !T.Bad(); ++i)
    {
        const double Angle = Angles[i % 16][0], Wanted[2] = {sin(Angle), cos(Angle)};

        for (UINT c = 0; c < 4; ++c)
        {
            /* A float near 25000 radians is off by up to 0.002. */
            const int Value = Got.At(i % 16, i / 16) >> c * 8 & 255;
            const int Want = (int)((Wanted[c & 1] * 0.5 + 0.5) * 255 + 0.5);

            if (abs(Value - Want) > 2)
                T.Fail("%s: %s of %d/1000 radians is %d/255, expected %d/255", i < 16 ? "VS" : "PS",
                       c & 1 ? "cosine" : "sine", (int)(Angle * 1000), Value, Want);
        }
    }
}

const Case LimitCases[] =
{
    {"limits_temps", 0, Temps, "pixel shader with 54 registers of four components, no scratch buffer"},
    {"limits_large_angles", 0, LargeAngles, "sine and cosine of up to 4000 turns in VS and PS"},
    {"limits_nested_blocks", 0, NestedBlocks, "57 conditions and 3 loops within one another"},
    /* The HLSL compiler of Wine copies the table and the inputs into arrays, which need the scratch buffer. */
    {"limits_constant_table", GATE_SCRATCH, ConstantTable, "table of 1500 constants in the code"},
    {"limits_gs_inputs", GS | GATE_SCRATCH, GsInputs, "geometry shader reads 6 vertices of 15 vectors"},
    {"limits_scratch_ps", GATE_SCRATCH, PsTemps, "pixel shader with 200 registers"},
    {"limits_scratch_ps_waves", GATE_SCRATCH, PsWaves, "same, 100 registers, 512x512 pixels"},
    {"limits_scratch_array", GATE_SCRATCH, PsArray, "pixel shader with an array of 300 elements"},
    {"limits_scratch_large_array", GATE_SCRATCH, PsLargeArray, "same, 4000 elements"},
    {"limits_scratch_vs", GATE_SCRATCH, VsTemps, "vertex shader with 200 registers"},
    {"limits_scratch_gs", GS | GATE_SCRATCH, GsTemps, "geometry shader with 200 registers"},
    {"limits_scratch_mixed", GATE_SCRATCH, MixedDraws, "draws with 8, 400 and 1000 values take turns"},
};
const UINT LimitCaseCount = ARRAYSIZE(LimitCases);
