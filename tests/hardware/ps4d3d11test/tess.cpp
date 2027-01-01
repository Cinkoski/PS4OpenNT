/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hull shaders, tessellator, domain shaders and their rasterization
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Except in the cases for resources, the factors come from the vertices, and the domain
 * shaders compute the position of each patch from its number.
 *
 * No expected pixel depends on rounding: filled shapes end at pixel edges, points are
 * snapped to pixel centers, and lines pass 0.2 pixels beside the centers.
 */
#include "test.h"

enum
{
    TESS = GATE_TESS | GATE_FL11,
    TESS_GS = TESS | GS | GATE_TESS_GS,
    TESS_SO = TESS_GS | SOGS,
};

static UINT Smaller(UINT a, UINT b) { return a < b ? a : b; }
static UINT Larger(UINT a, UINT b) { return a > b ? a : b; }

/* Vertex number, and the tessellation factor that the hull shader takes from it. */
struct Vertex
{
    UINT Id;
    float Factor;
};

static const char TessVs[] =
    "struct VO { uint id : ID; float f : FACTOR; };\n"
    "VO main(uint id : ID, float f : FACTOR) { VO o; o.id = id; o.f = f; return o; }\n";

/* DOMAIN 2, 3 and 4 is isoline, tri and quad; IN and OUT are the control points. PLAIN
 * has the outputs of a vertex shader that can also feed the pixel shader. */
#define TESS_TYPES \
    "struct VO { PLAIN uint id : ID; float f : FACTOR; };\n" \
    "struct PC {\n" \
    "#if DOMAIN == 4\n  float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor;\n" \
    "#elif DOMAIN == 3\n  float e[3] : SV_TessFactor; float i : SV_InsideTessFactor;\n" \
    "#else\n  float e[2] : SV_TessFactor;\n#endif\n" \
    "  uint patch_number : PATCH; uint prim : PRIM; };\n"

static const char TessHs[] =
    TESS_TYPES
    "#if NO_PRIMITIVE\nPC Constants(InputPatch<VO, IN> v) {\n  uint prim = 0;\n"
    "#else\nPC Constants(InputPatch<VO, IN> v, uint prim : SV_PrimitiveID) {\n#endif\n"
    "  PC c;\n"
    "  [unroll] for (uint k = 0; k < DOMAIN; ++k) c.e[k] = v[k % IN].f;\n"
    "#if DOMAIN == 4\n  c.i[0] = v[1 % IN].f; c.i[1] = v[2 % IN].f;\n"
    "#elif DOMAIN == 3\n  c.i = v[1 % IN].f;\n#endif\n"
    "  c.patch_number = v[0].id / IN; c.prim = prim; return c;\n"
    "}\n"
    "[domain(DOMAIN_NAME)] [partitioning(PARTITIONING)] [outputtopology(OUTPUT)]\n"
    "[outputcontrolpoints(OUT)] [patchconstantfunc(\"Constants\")]\n"
    "VO main(InputPatch<VO, IN> v, uint i : SV_OutputControlPointID) {\n"
    "#if IN == OUT\n  return v[i];\n"
    "#else\n  VO o = v[i % IN]; o.id = v[i % IN].id * 2 + i / IN; o.f = v[0].f; return o;\n#endif\n"
    "}\n";

/* Every patch covers SIZE pixels in its own CELL. */
static const char FillDs[] =
    TESS_TYPES
    "[domain(DOMAIN_NAME)]\n"
    "#if DOMAIN == 4\nGO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
    "#else\nGO main(PC c, float3 b : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n  float2 d = b.yz;\n#endif\n"
    "  GO o; uint n = c.patch_number;\n"
    "  o.p = Corner((n % COLUMNS) * CELL + d.x * SIZE, (n / COLUMNS) * CELL + d.y * SIZE);\n"
    "  o.c = Color((n + 1) & 255, (c.prim + 1) & 255, v[OUT - 1].id & 255, 255); return o;\n"
    "}\n";

struct Shape
{
    UINT Domain, In, Out;
    const char *Partitioning, *Output;
    UINT Columns, Cell;
    float Size;
    const char *Plain;
    bool NoPrimitive;       /* No shader reads SV_PrimitiveID; it counts as zero. */
};

/* The factors take the point order of the patch: edge k has that of point k % In. */
typedef float (*FACTORS)(UINT Patch, UINT Point);

static float MixedFactors(UINT Patch, UINT Point)
{
    static const float Values[] = {1, 2, 3, 4, 5, 6, 7, 8, 11, 16, 2.5f};
    return Values[(Patch * 3 + Point * 5) % ARRAYSIZE(Values)];
}

static float Three(UINT, UINT) { return 3; }
static float Two(UINT, UINT) { return 2; }
static float Maximum(UINT, UINT) { return 64; }

static D3D11_PRIMITIVE_TOPOLOGY PatchList(UINT Points)
{
    return (D3D11_PRIMITIVE_TOPOLOGY)(D3D11_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + Points - 1);
}

static const D3D11_INPUT_ELEMENT_DESC VertexElements[] =
{
    {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    {"FACTOR", 0, DXGI_FORMAT_R32_FLOAT, 0, 4, D3D11_INPUT_PER_VERTEX_DATA, 0},
};

/* Bind numbered vertices for the vertex shader in Code. */
static void Vertices(Test &T, ID3DBlob *Code, UINT Count, UINT In, FACTORS Factors,
                     const D3D11_INPUT_ELEMENT_DESC *Elements = VertexElements,
                     UINT ElementCount = ARRAYSIZE(VertexElements))
{
    const UINT Stride = sizeof(Vertex), Offset = 0;
    Vertex *Data = (Vertex *)T.Memory(Count * sizeof(Vertex));

    for (UINT i = 0; i < Count; ++i)
    {
        Data[i].Id = i;
        Data[i].Factor = Factors(i / In, i % In);
    }
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data, Count * sizeof(Vertex));
    T.Layout(Elements, ElementCount, Code);
    if (!T.Bad())
        T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Offset);
}

/* Bind the hull shader of the shape and the domain shader in Source; returns the latter. */
static ID3DBlob *HullAndDomain(Test &T, const Shape &S, const char *Source)
{
    static const char *const Names[] = {"\"isoline\"", "\"tri\"", "\"quad\""};
    char Text[8][16];
    D3D_SHADER_MACRO Macros[] =
    {
        {"DOMAIN", Text[0]}, {"IN", Text[1]}, {"OUT", Text[2]}, {"COLUMNS", Text[3]}, {"CELL", Text[4]},
        {"SIZE", Text[5]}, {"DOMAIN_NAME", Names[S.Domain - 2]}, {"PARTITIONING", S.Partitioning},
        {"OUTPUT", S.Output}, {"PLAIN", S.Plain ? S.Plain : ""},
        {"NO_PRIMITIVE", S.NoPrimitive ? "1" : "0"}, {NULL, NULL}
    };

    sprintf(Text[0], "%u", S.Domain);
    sprintf(Text[1], "%u", S.In);
    sprintf(Text[2], "%u", S.Out);
    sprintf(Text[3], "%u", S.Columns);
    sprintf(Text[4], "%u", S.Cell);
    sprintf(Text[5], "%u.%u", (UINT)S.Size, (UINT)(S.Size * 10) % 10);
    T.Hs(TessHs, Macros);
    ID3DBlob *Code = T.Compile("ds_5_0", Source, Macros);
    T.Ds(Code);
    T.Topology(PatchList(S.In));
    return Code;
}

static void Pipeline(Test &T, const Shape &S, const char *Source, UINT VertexCount, FACTORS Factors)
{
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);

    T.Vs(Code);
    Vertices(T, Code, VertexCount, S.In, Factors);
    HullAndDomain(T, S, Source);
    T.Ps(PsColor);
}

/* What FillDs leaves of patch Number, drawn as primitive Primitive. */
static UINT FillColor(const Shape &S, UINT Number, UINT Primitive)
{
    const UINT Last = Number * S.In + (S.Out - 1) % S.In;
    const UINT Id = S.In == S.Out ? Last : Last * 2 + (S.Out - 1) / S.In;

    return PIXEL((Number + 1) & 255, (Primitive + 1) & 255, Id & 255, 255);
}

static void FillExpected(Pixels &Image, const Shape &S, UINT Number, UINT Primitive)
{
    const UINT x = Number % S.Columns * S.Cell, y = Number / S.Columns * S.Cell, Size = (UINT)S.Size;

    /* A triangle has legs of Size + 0.5 pixels, so no pixel center is near its long edge. */
    for (UINT j = 0; j < Size; ++j)
        for (UINT i = 0; i < Size; ++i)
            if (S.Domain == 4 || i + j < Size)
                Image.At(x + i, y + j) = FillColor(S, Number, Primitive);
}

/* ------------------------------------------------------------- domains -- */

static void Fill(Test &T, const Shape &S, UINT Patches, FACTORS Factors, UINT Extra = 0)
{
    const UINT Rows = (Patches + S.Columns - 1) / S.Columns;

    T.Targets(S.Columns * S.Cell, Rows * S.Cell);
    Pipeline(T, S, FillDs, Patches * S.In + Extra, Factors);
    T.Draw(Patches * S.In + Extra);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < Patches; ++i)
        FillExpected(Expected, S, i, i);
    T.Expect(Expected);
}

static const Shape Quad = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", 6, 20, 17.0f};
static const Shape Tri = {3, 3, 3, "\"integer\"", "\"triangle_cw\"", 6, 20, 17.5f};

static void QuadDomain(Test &T) { Fill(T, Quad, 24, MixedFactors); }
static void TriDomain(Test &T) { Fill(T, Tri, 24, MixedFactors); }

static float LineFactors(UINT Patch, UINT Point)
{
    /* Density and detail of each patch. */
    static const float Values[][2] = {{1, 1}, {2, 2}, {3, 5}, {8, 8}, {5, 3}, {4, 16}, {1, 64}, {7, 7}};
    return Point < 2 ? Values[Patch % 8][Point] : 0;
}

/* Line k of a patch goes through row 2k. Both ends lie between the pixels, so the
 * direction of the line does not matter. */
static const char LineDs[] =
    TESS_TYPES
    "[domain(\"isoline\")]\n"
    "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
    "  GO o; uint n = c.patch_number; float k = floor(d.y * c.e[0] + 0.5);\n"
    "  o.p = Corner((n % COLUMNS) * CELL + d.x * SIZE, (n / COLUMNS) * CELL + k * 2 + 0.7);\n"
    "  o.c = Color(n + 1, (uint)k + 1, v[1].id, 255); return o;\n"
    "}\n";

static void PassThrough(Test &T, UINT Points, bool Primitive);

static void Isolines(Test &T, bool Geometry)
{
    static const Shape S = {2, 2, 2, "\"integer\"", "\"line\"", 4, 32, 24.0f};

    T.Targets(128, 64);
    Pipeline(T, S, LineDs, 8 * S.In, LineFactors);
    if (Geometry)
        PassThrough(T, 2, false);
    T.Draw(8 * S.In);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 8; ++n)
        for (UINT k = 0; k < (UINT)LineFactors(n, 0); ++k)
            Expected.Rect(n % 4 * 32, n / 4 * 32 + k * 2, 24, 1, PIXEL(n + 1, k + 1, n * 2 + 1, 255));
    T.Expect(Expected);
}

static void IsolineDomain(Test &T) { Isolines(T, false); }

/* -------------------------------------------------------- partitioning -- */

enum PARTITIONING { INTEGER, POW2, FRACTIONAL_EVEN, FRACTIONAL_ODD };

/*
 * Points on an edge with the given factor, as the Direct3D 11 functional specification
 * defines them. A fractional factor mixes the positions for the next lower and the next
 * higher number of segments, where one point of each half is new.
 */
static UINT EdgePoints(PARTITIONING Mode, float Factor, float *Points)
{
    UINT Segments, Floor, Ceiling, Split, Half, Value;
    float HalfFactor, Fraction;
    bool Odd;

    if (Mode == INTEGER || Mode == POW2)
    {
        Segments = (UINT)Factor + (Factor > (UINT)Factor);
        for (UINT i = 0; i <= Segments; ++i)
            Points[i] = (float)i / Segments;
        return Segments + 1;
    }
    Odd = Mode == FRACTIONAL_ODD;
    if (Factor < (Odd ? 1.0f : 2.0f))
        Factor = Odd ? 1.0f : 2.0f;
    HalfFactor = (Factor + Odd) / 2;
    Floor = (UINT)HalfFactor;
    Fraction = HalfFactor - Floor;
    Ceiling = Floor + (Fraction > 0);
    /* The index of the new point: the bits of the lower count below its highest one. */
    Value = Floor - Odd;
    for (Half = 1; Half * 2 <= Value; Half *= 2) {}
    Split = Value ? (Value - Half) * 2 + 1 : 0;
    Segments = Ceiling * 2 - Odd;
    for (UINT i = 0; i <= Segments; ++i)
    {
        const UINT Index = Smaller(i, Segments - i);
        const UINT Lower = Index > Split && Fraction > 0 ? Index - 1 : Index;
        float Position = (float)Lower / (Floor * 2 - Odd) * (1 - Fraction) + (float)Index / Segments * Fraction;

        if (Index == Ceiling)
            Position = 0.5f;
        Points[i] = i > Segments - i ? 1 - Position : Position;
    }
    return Segments + 1;
}

static const char PointDs[] =
    TESS_TYPES
    "[domain(\"isoline\")]\n"
    "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
    "  GO o; o.p = Center(floor(d.x * SIZE + 0.5), c.patch_number * 2);\n"
    "  o.c = Color(c.patch_number + 1, c.prim + 1, v[0].id, 255); return o;\n"
    "}\n";

static const float *DetailFactors; /* Of the case that runs. */
static float PartitioningFactors(UINT Patch, UINT Point) { return Point ? DetailFactors[Patch] : 1; }
static float QuadPartitioningFactors(UINT Patch, UINT Point) { return DetailFactors[(Patch * 3 + Point) % 12]; }

static void Partitioning(Test &T, PARTITIONING Mode)
{
    static const char *const Names[] = {"\"integer\"", "\"pow2\"", "\"fractional_even\"", "\"fractional_odd\""};
    /* Where the tessellator has to round pow2 factors is not specified, so none needs it. */
    static const float Factors[][12] =
    {
        {1, 2, 2.25f, 3, 4, 5, 7.5f, 9, 12, 16, 24, 64},
        {1, 2, 4, 8, 16, 32, 64, 1, 2, 4, 8, 16},
        {1, 2, 2.5f, 3.25f, 4, 5.5f, 6.75f, 8.5f, 11.5f, 14.75f, 21.5f, 64},
        {1, 1.5f, 2.25f, 3, 3.75f, 4.5f, 5.5f, 6.75f, 10.5f, 12.75f, 17.75f, 19.5f},
    };
    const Shape Lines = {2, 2, 2, Names[Mode], "\"point\"", 1, 1, 128.0f};
    const Shape Quads = {4, 4, 4, Names[Mode], "\"triangle_cw\"", 6, 21, 19.0f};

    /* Top: the points of one edge per factor. Bottom: patches without gaps between
     * edges of different factors. */
    DetailFactors = Factors[Mode];
    T.Targets(132, 72);
    Pipeline(T, Lines, PointDs, 12 * Lines.In, PartitioningFactors);
    T.Draw(12 * Lines.In);
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);
    Vertices(T, Code, 18 * Quads.In, Quads.In, QuadPartitioningFactors);
    HullAndDomain(T, Quads, FillDs);
    T.Draw(6 * Quads.In, 12 * Quads.In);

    Pixels Expected = T.Image();
    for (UINT n = 0; n < 12; ++n)
    {
        float Points[80];
        const UINT Count = EdgePoints(Mode, Factors[Mode][n], Points);

        for (UINT i = 0; i < Count; ++i)
        {
            const float x = Points[i] * Lines.Size;
            const float Distance = x - (UINT)x - 0.5f;

            /* The hardware has 16 fractional bits for a location. */
            if (Distance > -0.04f && Distance < 0.04f)
                T.Fail("test bug: factor %u needs an exact tessellator", n);
            Expected.At((UINT)(x + 0.5f), n * 2) = PIXEL(n + 1, n + 1, n * 2, 255);
        }
    }
    for (UINT n = 0; n < 6; ++n)
        FillExpected(Expected, Quads, n + 12, n);
    T.Expect(Expected);
}

static void PartInteger(Test &T) { Partitioning(T, INTEGER); }
static void PartPow2(Test &T) { Partitioning(T, POW2); }
static void PartEven(Test &T) { Partitioning(T, FRACTIONAL_EVEN); }
static void PartOdd(Test &T) { Partitioning(T, FRACTIONAL_ODD); }

static float CullingFactors(UINT Patch, UINT Point)
{
    /* A factor of zero, a negative one and a NaN each remove the patch. */
    static const UINT Nan = 0x7fc00000;
    const float Bad[] = {0, -1, *(const float *)&Nan};
    return Patch % 2 && Point == Patch / 2 % 4 ? Bad[Patch / 2 % 3] : 3;
}

static void CulledPatches(Test &T)
{
    T.Targets(120, 80);
    Pipeline(T, Quad, FillDs, 24 * Quad.In, CullingFactors);
    T.Draw(24 * Quad.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 24; i += 2)
        FillExpected(Expected, Quad, i, i);
    T.Expect(Expected);
}

/* ------------------------------------------------------- rasterization -- */

static void Winding(Test &T, Shape S)
{
    /* Columns: cull none, back and front. Rows: triangle_cw and triangle_ccw. U goes to
     * the right and V down, so triangle_cw is clockwise on the target: the front. */
    static const D3D11_CULL_MODE Modes[] = {D3D11_CULL_NONE, D3D11_CULL_BACK, D3D11_CULL_FRONT};

    S.Columns = 3;
    T.Targets(60, 40);
    Pipeline(T, S, FillDs, 6 * S.In, Three);
    Pixels Expected = T.Image();
    for (UINT Row = 0; Row < 2; ++Row)
    {
        S.Output = Row ? "\"triangle_ccw\"" : "\"triangle_cw\"";
        HullAndDomain(T, S, FillDs);
        for (UINT i = 0; i < 3; ++i)
        {
            T.Cull(Modes[i]);
            T.Draw(S.In, (Row * 3 + i) * S.In);
            if (i == 0 || (i == 1) == (Row == 0))
                FillExpected(Expected, S, Row * 3 + i, 0);
        }
    }
    T.Expect(Expected);
}

static void WindingQuad(Test &T) { Winding(T, Quad); }
static void WindingTri(Test &T) { Winding(T, Tri); }

static void RasterizerState(Test &T, D3D11_FILL_MODE Fill, INT DepthBias)
{
    D3D11_RASTERIZER_DESC Desc = {};
    ID3D11RasterizerState *State = NULL;

    Desc.FillMode = Fill;
    Desc.CullMode = D3D11_CULL_NONE;
    Desc.DepthClipEnable = TRUE;
    Desc.DepthBias = DepthBias;
    if (T.Bad() || !T.Check(T.Dev->CreateRasterizerState(&Desc, &State), "CreateRasterizerState"))
        return;
    T.Ctx->RSSetState(State);
    State->Release();       /* The context keeps it. */
}

static void Wireframe(Test &T)
{
    /* Triangles with one corner at (0.7, 0.7) of their cell. The rows and columns of the
     * two straight edges are certain. The slanted lines must exist, but which pixels they
     * light is not compared. */
    static const char WireDs[] =
        TESS_TYPES
        "[domain(\"tri\")]\n"
        "GO main(PC c, float3 b : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
        "  GO o; uint n = c.patch_number;\n"
        "  o.p = Corner(n * CELL + b.y * SIZE + 0.7, b.z * SIZE + 0.7);\n"
        "  o.c = Color(n + 1, 2, v[2].id, 255); return o;\n"
        "}\n";
    static const Shape S = {3, 3, 3, "\"integer\"", "\"triangle_cw\"", 2, 32, 24.0f};
    const UINT Leg = 24;

    T.Targets(64, 32);
    /* Patch 0 is one triangle. Patch 1 has six, which meet at one third of the legs. */
    Pipeline(T, S, WireDs, 2 * S.In, [](UINT Patch, UINT) { return Patch ? 2.0f : 1.0f; });
    RasterizerState(T, D3D11_FILL_WIREFRAME, 0);
    T.Draw(2 * S.In);
    Pixels Got = T.ReadTexture(T.Target(0));
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 2; ++n)
    {
        const UINT Color = PIXEL(n + 1, 2, n * 3 + 2, 255);
        UINT Slanted = 0, Inner = 0;

        for (UINT j = 0; j < 32; ++j)
        {
            for (UINT i = 0; i < 32; ++i)
            {
                const UINT x = n * 32 + i;
                const bool Band = i + j + 2 >= Leg && i + j <= Leg + 2 && i <= Leg + 1 && j <= Leg + 1;
                const bool Lit = Got.At(x, j) == Color;

                if (Band || (i + j == 0) || (n == 1 && i && j && i + j < Leg))
                {
                    Expected.At(x, j) = Lit ? Color : CLEAR;
                    Slanted += Lit && Band;
                    Inner += Lit && !Band && i && j;
                }
                else if ((i == 0 || j == 0) && i + j < Leg)
                    Expected.At(x, j) = Color;
            }
        }
        /* The six inner lines are 8 to 18 pixels long; the area has 210 pixels. */
        if (Slanted < Leg - 2 || Slanted > 3 * Leg || (n == 1 && (Inner < 30 || Inner > 120)))
            T.Fail("wireframe of patch %u: %u pixels on the slanted edge, %u inside", n, Slanted, Inner);
    }
    T.Expect(Expected);
}

static void DepthBias(Test &T)
{
    /* Four layers at the same depth. The bias brings the second one closer and the last
     * one further away, so LESS accepts only the second one where they overlap. */
    static const char DepthDs[] =
        TESS_TYPES
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
        "  GO o; uint n = c.patch_number; uint layer = n / 4; n %= 4;\n"
        "  o.p = Corner(n * CELL + layer * 4 + d.x * SIZE, d.y * SIZE);\n"
        "  o.c = Color(n + 1, layer + 1, v[3].id, 255); return o;\n"
        "}\n";
    static const Shape S = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", 4, 32, 16.0f};
    static const INT Bias[] = {0, -4096, 0, 4096};
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *State = NULL;

    T.Targets(128, 16);
    ID3D11DepthStencilView *View = T.Dsv(T.Texture(DXGI_FORMAT_D32_FLOAT, 128, 16, 1, D3D11_BIND_DEPTH_STENCIL));
    ID3D11RenderTargetView *Target = T.TargetView(0);
    Pipeline(T, S, DepthDs, 16 * S.In, Two);
    Desc.DepthEnable = TRUE;
    Desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    Desc.DepthFunc = D3D11_COMPARISON_LESS;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &State), "CreateDepthStencilState"))
        return;
    T.Ctx->ClearDepthStencilView(View, D3D11_CLEAR_DEPTH, 1.0f, 0);
    T.Ctx->OMSetRenderTargets(1, &Target, View);
    T.Ctx->OMSetDepthStencilState(State, 0);
    State->Release();       /* The context keeps it. */
    Pixels Expected = T.Image();
    for (UINT Layer = 0; Layer < ARRAYSIZE(Bias); ++Layer)
    {
        RasterizerState(T, D3D11_FILL_SOLID, Bias[Layer]);
        T.Draw(4 * S.In, Layer * 4 * S.In);
    }
    /* Each layer starts 4 pixels further right, so its last 4 columns have no depth yet. */
    for (UINT n = 0; n < 4; ++n)
    {
        for (UINT Layer = 0; Layer < ARRAYSIZE(Bias); ++Layer)
        {
            const UINT Color = PIXEL(n + 1, Layer + 1, ((Layer * 4 + n) * 4 + 3) & 255, 255);

            if (Layer == 1)
                Expected.Rect(n * 32 + 4, 0, 16, 16, Color);
            else
                Expected.Rect(n * 32 + (Layer ? Layer * 4 + 12 : 0), 0, Layer ? 4 : 16, 16, Color);
        }
    }
    T.Expect(Expected);
}

/* ------------------------------------------------------ control points -- */

static float SpanFactors(UINT Patch, UINT Point);
static UINT SpanPoints; /* Output control points of the case that runs. */

/* Pixel i of row n shows control point i of patch n. */
static const char SpanHs[] =
    TESS_TYPES
    "PC Constants(InputPatch<VO, IN> v, uint prim : SV_PrimitiveID) {\n"
    "  PC c; uint sum = 0;\n"
    "  [unroll] for (uint k = 0; k < IN; ++k) sum += v[k].id;\n"
    "  c.e[0] = 1; c.e[1] = v[0].f; c.patch_number = v[0].id / IN; c.prim = sum; return c;\n"
    "}\n"
    "[domain(\"isoline\")] [partitioning(\"integer\")] [outputtopology(\"point\")]\n"
    "[outputcontrolpoints(OUT)] [patchconstantfunc(\"Constants\")]\n"
    "VO main(InputPatch<VO, IN> v, uint i : SV_OutputControlPointID, uint prim : SV_PrimitiveID) {\n"
    "#if IN == OUT\n  return v[i];\n"
    "#else\n  VO o; o.id = v[i % IN].id + 64 * (i / IN) + prim; o.f = v[0].f; return o;\n#endif\n"
    "}\n";
static const char SpanDs[] =
    TESS_TYPES
    "[domain(\"isoline\")]\n"
    "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
    "  GO o; uint i = (uint)(d.x * c.e[1] + 0.5); uint id = v[min(i, OUT - 1)].id;\n"
    "  o.p = Center(i, c.patch_number); o.c = Color(id & 255, c.prim & 255, c.prim >> 8, i); return o;\n"
    "}\n";

static float SpanFactors(UINT, UINT) { return (float)Larger(SpanPoints - 1, 1U); }

static void ControlPoints(Test &T, UINT In, UINT Out)
{
    const UINT Patches = 32;
    char InText[4], OutText[4];
    D3D_SHADER_MACRO Macros[] = {{"DOMAIN", "2"}, {"IN", InText}, {"OUT", OutText}, {"PLAIN", ""}, {NULL, NULL}};

    sprintf(InText, "%u", In);
    sprintf(OutText, "%u", Out);
    SpanPoints = Out;
    T.Targets(32, Patches);
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);
    T.Vs(Code);
    Vertices(T, Code, Patches * In, In, SpanFactors);
    T.Hs(SpanHs, Macros);
    T.Ds(SpanDs, Macros);
    T.Ps(PsColor);
    T.Topology(PatchList(In));
    T.Draw(Patches * In);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < Patches; ++n)
    {
        const UINT Sum = n * In * In + In * (In - 1) / 2;

        for (UINT i = 0; i < Larger(Out, 2U); ++i)
        {
            const UINT k = Smaller(i, Out - 1);
            const UINT Id = n * In + k % In + (In == Out ? 0 : 64 * (k / In) + n);
            Expected.At(i, n) = PIXEL(Id & 255, Sum & 255, Sum >> 8 & 255, i);
        }
    }
    T.Expect(Expected);
}

static void Points1(Test &T) { ControlPoints(T, 1, 1); }
static void Points3(Test &T) { ControlPoints(T, 3, 3); }
static void Points4(Test &T) { ControlPoints(T, 4, 4); }
static void Points32(Test &T) { ControlPoints(T, 32, 32); }
static void Points3To12(Test &T) { ControlPoints(T, 3, 12); }
static void Points32To1(Test &T) { ControlPoints(T, 32, 1); }

/* --------------------------------------------------------------- draws -- */

static void ManyPatches(Test &T)
{
    /* Far more than fit one thread group or the off-chip ring. */
    static const Shape S = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", 64, 3, 2.0f};
    Fill(T, S, 64 * 64, Three);
}

static void MaximumFactors(Test &T)
{
    static const Shape S = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", 6, 20, 16.0f};
    static const Shape Odd = {3, 3, 3, "\"fractional_odd\"", "\"triangle_cw\"", 6, 20, 16.5f};

    /* fractional_odd ends at 63. More patches in one draw fail on llvmpipe. */
    T.Targets(120, 40);
    Pipeline(T, S, FillDs, 12 * S.In, Maximum);
    T.Draw(6 * S.In);
    HullAndDomain(T, Odd, FillDs);
    T.Draw(6 * Odd.In, 6 * Odd.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 6; ++i)
    {
        FillExpected(Expected, S, i, i);
        FillExpected(Expected, Odd, 6 + i, i);
    }
    T.Expect(Expected);
}

static void IncompletePatch(Test &T) { Fill(T, Quad, 7, Three, 3); }

static void PrimitiveIdInPs(Test &T)
{
    /* The ID counts from zero in every draw, also when the first vertex is not zero. */
    T.Targets(120, 80);
    Pipeline(T, Quad, FillDs, 24 * Quad.In, MixedFactors);
    T.Ps("float4 main(float4 p : SV_Position, float4 c : COLOR, uint id : SV_PrimitiveID) : SV_Target {\n"
         "  return float4(c.r, (id + 100) / 255.0, c.b, id == (uint)(c.g * 255 + 0.5) - 1 ? 1 : 0); }\n");
    T.Draw(17 * Quad.In);
    T.Draw(7 * Quad.In, 17 * Quad.In);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 24; ++n)
        FillExpected(Expected, Quad, n, (n < 17 ? n : n - 17) + 99);
    T.Expect(Expected);
}

static void VertexBuffers(Test &T)
{
    /* Position, color and factor from slots 0, 1 and 5, with their own strides and
     * offsets. The shapes come from the control points. */
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"FACTOR", 0, DXGI_FORMAT_R16G16_FLOAT, 5, 4, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    static const char Types[] =
        "struct VO { float2 p : POSITION; float4 c : COLOR; float2 f : FACTOR; };\n"
        "struct PC { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; };\n";
    static const UINT Slots[] = {0, 1, 5}, Strides[] = {20, 4, 12}, Offsets[] = {40, 12, 24};
    const UINT Patches = 8, First = 4, Count = First + Patches * 4;
    char Source[1024];
    BYTE *Data[3];

    for (UINT s = 0; s < 3; ++s)
        Data[s] = (BYTE *)T.Memory(Offsets[s] + Count * Strides[s]);
    T.Targets(80, 40);
    for (UINT i = First; i < Count; ++i)
    {
        const UINT n = (i - First) / 4, Corner = (i - First) % 4;
        const float Position[] = {n % 4 * 20.0f + Corner % 2 * (10 + n), n / 4 * 20.0f + Corner / 2 * (18 - n)};
        const UINT Color = PIXEL(n * 20 + 10, 100 + n, 200 - n, 255);
        const USHORT Halves[] = {(USHORT)(n % 2 ? 0x4200 : 0x4000), 0x4400}; /* 2 or 3, and 4 */

        memcpy(Data[0] + Offsets[0] + i * Strides[0] + 8, Position, sizeof(Position));
        memcpy(Data[1] + Offsets[1] + i * Strides[1], &Color, sizeof(Color));
        memcpy(Data[2] + Offsets[2] + i * Strides[2] + 4, Halves, sizeof(Halves));
    }
    sprintf(Source, "%sVO main(VO i) { return i; }\n", Types);
    ID3DBlob *Code = T.Compile("vs_5_0", Source);
    T.Vs(Code);
    T.Layout(Elements, ARRAYSIZE(Elements), Code);
    for (UINT s = 0; s < 3; ++s)
    {
        ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data[s], Offsets[s] + Count * Strides[s]);
        if (!T.Bad())
            T.Ctx->IASetVertexBuffers(Slots[s], 1, &Buffer, &Strides[s], &Offsets[s]);
    }
    sprintf(Source, "%s"
            "PC Constants(InputPatch<VO, 4> v) {\n"
            "  PC c; c.e[0] = v[0].f.x; c.e[1] = v[1].f.y; c.e[2] = v[2].f.x; c.e[3] = v[3].f.y;\n"
            "  c.i[0] = v[0].f.x; c.i[1] = v[0].f.y; return c; }\n"
            "[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")]\n"
            "[outputcontrolpoints(4)] [patchconstantfunc(\"Constants\")]\n"
            "VO main(InputPatch<VO, 4> v, uint i : SV_OutputControlPointID) { return v[i]; }\n", Types);
    T.Hs(Source);
    sprintf(Source, "%s"
            "[domain(\"quad\")]\n"
            "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, 4> v) {\n"
            "  GO o; float2 p = lerp(lerp(v[0].p, v[1].p, d.x), lerp(v[2].p, v[3].p, d.x), d.y);\n"
            "  o.p = Corner(p.x, p.y); o.c = v[3].c; return o; }\n", Types);
    T.Ds(Source);
    T.Ps(PsColor);
    T.Topology(PatchList(4));
    T.Draw(Patches * 4, First);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < Patches; ++n)
        Expected.Rect(n % 4 * 20, n / 4 * 20, 10 + n, 18 - n, PIXEL(n * 20 + 10, 100 + n, 200 - n, 255));
    T.Expect(Expected);
}

/* Two shapes and a plain draw take turns. */
static void Alternating(Test &T)
{
    /* The vertex shader is the same with and without tessellation. */
    static const char Source[] =
        "struct VO { float4 p : SV_Position; float4 c : COLOR; uint id : ID; float f : FACTOR; };\n"
        "VO main(uint id : ID, float f : FACTOR) {\n"
        "  VO o; uint n = id / 6, k = id % 6; float2 q;\n"
        "  q.x = k == 1 || k == 2 || k == 4; q.y = k == 2 || k == 4 || k == 5;\n"
        "  o.id = id; o.f = f; o.p = Corner((n % 6) * 20 + q.x * 17, (n / 6) * 20 + q.y * 17);\n"
        "  o.c = Color(n + 1, 77, 0, 255); return o; }\n";
    ID3D11HullShader *Hulls[2];
    ID3D11DomainShader *Domains[2];
    Shape Shapes[2] = {Quad, Tri};
    UINT Drawn = 0;

    Shapes[0].In = Shapes[1].In = 6;
    Shapes[0].Out = Shapes[1].Out = 6;
    Shapes[0].Plain = Shapes[1].Plain = "float4 p : SV_Position; float4 c : COLOR;";
    T.Targets(120, 80);
    ID3DBlob *Code = T.Compile("vs_5_0", Source);
    T.Vs(Code);
    Vertices(T, Code, 24 * 6, 6, MixedFactors);
    T.Ps(PsColor);
    for (UINT i = 0; i < 2; ++i)
    {
        HullAndDomain(T, Shapes[i], FillDs);
        if (T.Bad())
            return;
        T.Ctx->HSGetShader(&Hulls[i], NULL, NULL);
        T.Ctx->DSGetShader(&Domains[i], NULL, NULL);
        Hulls[i]->Release();        /* The test keeps them. */
        Domains[i]->Release();
    }
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 24; ++n)
    {
        const UINT Kind = n % 3;

        T.Ctx->HSSetShader(Kind < 2 ? Hulls[Kind] : NULL, NULL, 0);
        T.Ctx->DSSetShader(Kind < 2 ? Domains[Kind] : NULL, NULL, 0);
        T.Topology(Kind < 2 ? PatchList(6) : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        T.Draw(6, n * 6);
        if (Kind < 2)
            FillExpected(Expected, Shapes[Kind], n, 0);
        else
            Expected.Rect(n % 6 * 20, n / 6 * 20, 17, 17, PIXEL(n + 1, 77, 0, 255));
        ++Drawn;
    }
    T.Expect(Expected);
}

static void RejectedDraw(Test &T)
{
    /* A hull shader for four control points and a list with three: Direct3D does not say
     * what this draws. The PS4 driver must drop it and go on, so only it gets the draw. */
    T.Targets(120, 80);
    Pipeline(T, Quad, FillDs, 24 * Quad.In, Three);
    T.Draw(6 * Quad.In);
    if (GetModuleHandleA("ps4d3d11.dll"))
    {
        T.Topology(PatchList(3));
        T.Draw(6 * 3, 6 * Quad.In);
        T.Topology(PatchList(Quad.In));
    }
    T.Draw(6 * Quad.In, 18 * Quad.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 6; ++i)
    {
        FillExpected(Expected, Quad, i, i);
        FillExpected(Expected, Quad, 18 + i, i);
    }
    T.Expect(Expected);
}

/* ------------------------- indexed, instanced and indirect draws -- */

struct DrawArguments
{
    UINT Count, Instances, First;   /* First: vertex or index. */
    INT Base;
    UINT StartInstance;
};

enum { DIRECT = 0, INDEXED = 1, INDIRECT = 2 };

static void DrawAs(Test &T, UINT Kind, const DrawArguments &A)
{
    /* Large counts surround the arguments, so a wrong offset is visible. */
    const UINT Offset = 12;
    UINT Words[3 + 5 + 4];
    ID3D11Buffer *Buffer = NULL;

    if (Kind & INDIRECT)
    {
        UINT *Args = Words + Offset / 4;

        for (UINT i = 0; i < ARRAYSIZE(Words); ++i)
            Words[i] = 1000;
        *Args++ = A.Count;
        *Args++ = A.Instances;
        *Args++ = A.First;
        if (Kind & INDEXED)
            *Args++ = (UINT)A.Base;
        *Args = A.StartInstance;
        Buffer = T.Buffer(0, Words, sizeof(Words), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
    }
    if (T.Bad())
        return;
    if (Kind == (INDEXED | INDIRECT))
        T.Ctx->DrawIndexedInstancedIndirect(Buffer, Offset);
    else if (Kind == INDIRECT)
        T.Ctx->DrawInstancedIndirect(Buffer, Offset);
    else if (Kind == INDEXED && A.Instances == 1 && A.StartInstance == 0)
        T.Ctx->DrawIndexed(A.Count, A.First, A.Base);
    else if (Kind == INDEXED)
        T.Ctx->DrawIndexedInstanced(A.Count, A.Instances, A.First, A.Base, A.StartInstance);
    else
        T.Ctx->DrawInstanced(A.Count, A.Instances, A.First, A.StartInstance);
}

/* DATA: SV_VertexID, the element for the instance and the one for two instances. Each
 * instance has INSTANCE_CELLS cells after those of the instance before it. */
#define DRAW_PLAIN "nointerpolation uint3 x : DATA;"
static const char DrawVs[] =
    "struct VO { " DRAW_PLAIN " uint id : ID; float f : FACTOR; };\n"
    "VO main(uint id : ID, float f : FACTOR, uint a : INSTANCE, uint b : TWO_INSTANCES,\n"
    "        uint v : SV_VertexID, uint n : SV_InstanceID) {\n"
    "  VO o; o.id = id + n * INSTANCE_CELLS * IN; o.f = f;\n"
    "  o.x = uint3(v ^ (v >> 8) ^ (v >> 16), a, b); return o; }\n";

/* Red: primitive number. Green: vertex number. Blue and alpha: instance data. Each comes
 * from another control point. */
static const char DrawDs[] =
    TESS_TYPES
    "[domain(\"quad\")]\n"
    "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
    "  GO o; uint n = c.patch_number;\n"
    "  o.p = Corner((n % COLUMNS) * CELL + d.x * SIZE, (n / COLUMNS) * CELL + d.y * SIZE);\n"
    "  o.c = Color((c.prim + 1) & 255, v[3].x.x & 255, v[0].x.y & 255, v[2].x.z & 255); return o; }\n";

enum { INSTANCE_ELEMENTS = 1024 };
static UINT InstanceElement(UINT i) { return 17 + i * 5; }
static UINT TwoInstancesElement(UINT i) { return 201 - i * 3; }

/* Bind everything but the index buffer. VertexCount vertices exist, numbered from zero. */
static void DrawPipeline(Test &T, const Shape &S, UINT VertexCount, UINT InstanceCells, FACTORS Factors)
{
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        VertexElements[0], VertexElements[1],
        {"INSTANCE", 0, DXGI_FORMAT_R32_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TWO_INSTANCES", 0, DXGI_FORMAT_R32_UINT, 2, 0, D3D11_INPUT_PER_INSTANCE_DATA, 2},
    };
    const UINT Strides[] = {4, 4}, Offsets[] = {0, 0};
    char InText[4], CellsText[8];
    const D3D_SHADER_MACRO Macros[] = {{"IN", InText}, {"INSTANCE_CELLS", CellsText}, {NULL, NULL}};
    UINT *One = (UINT *)T.Memory(INSTANCE_ELEMENTS * 4), *Two = (UINT *)T.Memory(INSTANCE_ELEMENTS * 4);

    for (UINT i = 0; i < INSTANCE_ELEMENTS; ++i)
    {
        One[i] = InstanceElement(i);
        Two[i] = TwoInstancesElement(i);
    }
    sprintf(InText, "%u", S.In);
    sprintf(CellsText, "%u", InstanceCells);
    ID3DBlob *Code = T.Compile("vs_5_0", DrawVs, Macros);
    T.Vs(Code);
    Vertices(T, Code, VertexCount, S.In, Factors, Elements, ARRAYSIZE(Elements));
    ID3D11Buffer *Buffers[] =
    {
        T.Buffer(D3D11_BIND_VERTEX_BUFFER, One, INSTANCE_ELEMENTS * 4),
        T.Buffer(D3D11_BIND_VERTEX_BUFFER, Two, INSTANCE_ELEMENTS * 4)
    };
    if (!T.Bad())
        T.Ctx->IASetVertexBuffers(1, 2, Buffers, Strides, Offsets);
    HullAndDomain(T, S, DrawDs);
    T.Ps(PsColor);
}

/* Index of vertex Point in patch n of the index buffer. The patches take the cells
 * in another order, and all odd ones share a vertex, so the hardware can reuse it. */
static UINT DrawIndex(UINT n, UINT Point, UINT Patches)
{
    return n % 2 && Point == 3 ? 1 : (n * 5 + 2) % Patches * 4 + Point;
}

/* Bind an index buffer in which index First + i is DrawIndex() - Base. */
static void DrawIndices(Test &T, DXGI_FORMAT Format, UINT Offset, UINT First, UINT Patches, INT Base)
{
    const UINT Size = Format == DXGI_FORMAT_R32_UINT ? 4 : 2;
    const UINT Bytes = (Offset + (First + Patches * 4) * Size + 3) & ~3U;
    BYTE *Data = (BYTE *)T.Memory(Bytes);

    memset(Data, 0, Bytes);
    for (UINT i = 0; i < Patches * 4; ++i)
    {
        const UINT Index = DrawIndex(i / 4, i % 4, Patches) - (UINT)Base;
        memcpy(Data + Offset + (First + i) * Size, &Index, Size);
    }
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_INDEX_BUFFER, Data, Bytes);
    if (!T.Bad())
        T.Ctx->IASetIndexBuffer(Buffer, Format, Offset);
}

/* What a draw leaves. Patches is that of DrawIndices(). */
static void DrawExpected(Pixels &Image, const Shape &S, UINT Kind, const DrawArguments &A, UINT Patches,
                         UINT InstanceCells, bool UsesPrimitive = true)
{
    const UINT Size = (UINT)S.Size;

    for (UINT Instance = 0; Instance < A.Instances; ++Instance)
        for (UINT n = 0; n < A.Count / 4; ++n)
        {
            /* The vertex number counts from zero, or it is the index without the base. */
            const UINT Vertex = Kind & INDEXED ? DrawIndex(n, 3, Patches) - (UINT)A.Base : n * 4 + 3;
            const UINT Cell = Instance * InstanceCells +
                              (Kind & INDEXED ? DrawIndex(n, 0, Patches) : A.First + n * 4) / 4;
            const UINT Color = PIXEL(((UsesPrimitive ? n : 0) + 1) & 255,
                                     (Vertex ^ Vertex >> 8 ^ Vertex >> 16) & 255,
                                     InstanceElement(A.StartInstance + Instance) & 255,
                                     TwoInstancesElement(A.StartInstance + Instance / 2) & 255);

            Image.Rect(Cell % S.Columns * S.Cell, Cell / S.Columns * S.Cell, Size, Size, Color);
        }
}

static Shape DrawShape(UINT Columns, UINT Cell, float Size)
{
    const Shape S = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", Columns, Cell, Size, DRAW_PLAIN, false};
    return S;
}

/* One draw of Patches * Instances cells in rows of 6. */
static void DrawKind(Test &T, UINT Kind, DXGI_FORMAT Format, UINT Patches, UINT Instances, INT Base,
                     UINT StartInstance, UINT Extra = 0, bool Geometry = false)
{
    const Shape S = DrawShape(6, 20, 17);
    const UINT Skipped = Kind & INDEXED ? 0 : 2;    /* Patches before the first vertex. */
    const UINT Cells = Patches + Skipped;
    const DrawArguments A = {Patches * 4 + Extra, Instances, Kind & INDEXED ? 5 : Skipped * 4, Base, StartInstance};

    T.Targets(120, (Cells * Instances + 5) / 6 * 20);
    DrawPipeline(T, S, (Cells + 1) * 4, Cells, MixedFactors);
    if (Geometry)
        PassThrough(T, 3, false);
    if (Kind & INDEXED)
        DrawIndices(T, Format, 8 + (Format == DXGI_FORMAT_R16_UINT ? 2 : 0), A.First, Patches, Base);
    DrawAs(T, Kind, A);
    Pixels Expected = T.Image();
    DrawExpected(Expected, S, Kind, A, Patches, Cells);
    T.Expect(Expected);
}

/* The indices go around 65536, and the base vertex takes them back to the buffer. */
enum { BASE_16 = -300, BASE_32 = -65500 };

static void Indexed16(Test &T) { DrawKind(T, INDEXED, DXGI_FORMAT_R16_UINT, 24, 1, BASE_16, 0); }
static void Indexed32(Test &T) { DrawKind(T, INDEXED, DXGI_FORMAT_R32_UINT, 24, 1, BASE_32, 0); }
static void Instanced(Test &T) { DrawKind(T, DIRECT, DXGI_FORMAT_UNKNOWN, 7, 5, 0, 3); }
static void IndexedInstanced(Test &T) { DrawKind(T, INDEXED, DXGI_FORMAT_R16_UINT, 7, 5, BASE_16, 3); }
static void Indirect(Test &T) { DrawKind(T, INDIRECT, DXGI_FORMAT_UNKNOWN, 7, 5, 0, 3); }
static void IndexedIndirect(Test &T)
{
    DrawKind(T, INDEXED | INDIRECT, DXGI_FORMAT_R32_UINT, 7, 5, BASE_32, 3);
}

/* Every instance drops its last patch, and the next one begins with a new patch. */
static void InstancedIncomplete(Test &T) { DrawKind(T, DIRECT, DXGI_FORMAT_UNKNOWN, 5, 4, 0, 1, 3); }
static void IndirectIncomplete(Test &T) { DrawKind(T, INDIRECT, DXGI_FORMAT_UNKNOWN, 5, 4, 0, 1, 3); }

static void InstancedPrimitiveId(Test &T)
{
    /* The number that the PS sees restarts in every instance, as in the HS. */
    const Shape S = DrawShape(6, 20, 17);
    const DrawArguments A = {6 * 4, 4, 0, 0, 0};

    T.Targets(120, 80);
    DrawPipeline(T, S, 6 * 4, 6, MixedFactors);
    T.Ps("float4 main(float4 p : SV_Position, float4 c : COLOR, uint id : SV_PrimitiveID) : SV_Target {\n"
         "  return id + 1 == (uint)(c.r * 255 + 0.5) ? c : float4(1, id / 255.0, 0, 1); }\n");
    DrawAs(T, DIRECT, A);
    Pixels Expected = T.Image();
    DrawExpected(Expected, S, DIRECT, A, 6, 6);
    T.Expect(Expected);
}

/* Without SV_PrimitiveID the hardware may put patches of several instances in one group. */
static void SmallInstances(Test &T, bool NoPrimitive, bool Geometry = false)
{
    Shape S = DrawShape(32, 4, 3);
    const DrawArguments One = {4, 384, 0, 0, 7};

    S.NoPrimitive = NoPrimitive;
    T.Targets(128, 48);
    DrawPipeline(T, S, 4, 1, Three);
    if (Geometry)
        PassThrough(T, 3, false);
    DrawAs(T, DIRECT, One);
    Pixels Expected = T.Image();
    DrawExpected(Expected, S, DIRECT, One, 1, 1, !NoPrimitive);
    T.Expect(Expected);
}

static void OnePatchInstances(Test &T) { SmallInstances(T, false); }
static void OnePatchInstancesNoId(Test &T) { SmallInstances(T, true); }

static void ManyInstances(Test &T, UINT Kind)
{
    /* Each instance alone has more patches than a thread group or the off-chip ring. */
    const Shape S = DrawShape(64, 3, 2);
    const UINT Patches = 64 * 16, Instances = 5;
    const DrawArguments A = {Patches * 4, Instances, Kind & INDEXED ? 5U : 0U, Kind & INDEXED ? BASE_32 : 0, 2};

    T.Targets(192, 16 * Instances * 3);
    DrawPipeline(T, S, Patches * 4, Patches, Three);
    if (Kind & INDEXED)
        DrawIndices(T, DXGI_FORMAT_R32_UINT, 0, A.First, Patches, A.Base);
    DrawAs(T, Kind, A);
    Pixels Expected = T.Image();
    DrawExpected(Expected, S, Kind, A, Patches, Patches);
    T.Expect(Expected);
}

static void InstancedMany(Test &T) { ManyInstances(T, DIRECT); }
static void IndexedIndirectMany(Test &T) { ManyInstances(T, INDEXED | INDIRECT); }

static void MixedDraws(Test &T)
{
    /* All kinds take turns with strips that have cuts, instances and their own base. The
     * plain draws use the same hardware registers as other shader stages. */
    static const char Plain[] =
        "struct VO { float4 p : SV_Position; float4 c : COLOR; };\n"
        "VO main(uint id : ID, uint a : INSTANCE, uint n : SV_InstanceID) {\n"
        "  VO o; uint k = id % 4, cell = 32 + a % 4; id /= 4;\n"
        "  o.p = Corner(cell % 8 * 16 + k % 2 * 6 + id * 7, cell / 8 * 16 + k / 2 * 13);\n"
        "  o.c = Color(a, n + 1, id + 1, 255); return o; }\n";
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"INSTANCE", 0, DXGI_FORMAT_R32_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    static const USHORT Strip[] = {10, 11, 12, 13, 0xffff, 14, 15, 16, 17, 0};
    static const UINT Kinds[] = {DIRECT, INDEXED, INDIRECT, INDEXED | INDIRECT};
    const Shape S = DrawShape(8, 16, 13);
    ID3D11VertexShader *TessShader = NULL;
    ID3D11InputLayout *TessLayout = NULL;
    ID3D11HullShader *Hull = NULL;
    ID3D11DomainShader *Domain = NULL;

    T.Targets(128, 80);
    DrawPipeline(T, S, 32 * 4, 4, MixedFactors);
    if (T.Bad())
        return;
    T.Ctx->VSGetShader(&TessShader, NULL, NULL);
    T.Ctx->IAGetInputLayout(&TessLayout);
    T.Ctx->HSGetShader(&Hull, NULL, NULL);
    T.Ctx->DSGetShader(&Domain, NULL, NULL);
    TessShader->Release();          /* The test keeps them. */
    TessLayout->Release();
    Hull->Release();
    Domain->Release();
    ID3DBlob *Code = T.Compile("vs_5_0", Plain);
    ID3D11VertexShader *PlainShader = T.Vs(Code);
    ID3D11InputLayout *PlainLayout = T.Layout(Elements, ARRAYSIZE(Elements), Code);
    ID3D11Buffer *Cut = T.Buffer(D3D11_BIND_INDEX_BUFFER, Strip, sizeof(Strip));
    Pixels Expected = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(Kinds) && !T.Bad(); ++i)
    {
        /* Cells 8 i to 8 i + 7: two instances of four patches. The vertices of the
         * indexed ones begin at cell 8 i through the base vertex. */
        const UINT Kind = Kinds[i];
        const DrawArguments Strips = {9, 1, 0, -10, i};
        const DrawArguments A = {4 * 4, 2, Kind & INDEXED ? 0 : i * 32, Kind & INDEXED ? (INT)(i * 32) : 0, 10 + i};

        T.Ctx->VSSetShader(PlainShader, NULL, 0);
        T.Ctx->HSSetShader(NULL, NULL, 0);
        T.Ctx->DSSetShader(NULL, NULL, 0);
        T.Ctx->IASetInputLayout(PlainLayout);
        T.Ctx->IASetIndexBuffer(Cut, DXGI_FORMAT_R16_UINT, 0);
        T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        DrawAs(T, i % 2 ? INDEXED | INDIRECT : INDEXED, Strips);
        for (UINT Half = 0; Half < 2; ++Half)
            Expected.Rect((32 + InstanceElement(i) % 4) % 8 * 16 + Half * 7, 64, 6, 13,
                          PIXEL(InstanceElement(i), 1, Half + 1, 255));

        T.Ctx->VSSetShader(TessShader, NULL, 0);
        T.Ctx->HSSetShader(Hull, NULL, 0);
        T.Ctx->DSSetShader(Domain, NULL, 0);
        T.Ctx->IASetInputLayout(TessLayout);
        if (Kind & INDEXED)
            DrawIndices(T, DXGI_FORMAT_R16_UINT, 0, 0, 4, 0);
        T.Topology(PatchList(4));
        DrawAs(T, Kind, A);
        for (UINT Instance = 0; Instance < 2; ++Instance)
            for (UINT n = 0; n < 4; ++n)
            {
                const UINT Index = DrawIndex(n, 0, 4), Vertex = Kind & INDEXED ? DrawIndex(n, 3, 4) : n * 4 + 3;
                const UINT Cell = i * 8 + Instance * 4 + (Kind & INDEXED ? Index / 4 : n);

                Expected.Rect(Cell % 8 * 16, Cell / 8 * 16, 13, 13,
                              PIXEL(n + 1, Vertex, InstanceElement(10 + i + Instance), TwoInstancesElement(10 + i)));
            }
    }
    T.Expect(Expected);
}

/* ----------------------------------------------------------- resources -- */

enum { ON_VS, ON_HS, ON_DS, ON_PS, STAGES };

static void SetView(Test &T, UINT Stage, UINT Slot, ID3D11ShaderResourceView *View)
{
    if (T.Bad())
        return;
    if (Stage == ON_VS)
        T.Ctx->VSSetShaderResources(Slot, 1, &View);
    else if (Stage == ON_HS)
        T.Ctx->HSSetShaderResources(Slot, 1, &View);
    else if (Stage == ON_DS)
        T.Ctx->DSSetShaderResources(Slot, 1, &View);
    else
        T.Ctx->PSSetShaderResources(Slot, 1, &View);
}

static void SetSampler(Test &T, UINT Stage, UINT Slot, D3D11_FILTER Filter)
{
    ID3D11SamplerState *State = T.Sampler(Filter);

    if (T.Bad())
        return;
    if (Stage == ON_VS)
        T.Ctx->VSSetSamplers(Slot, 1, &State);
    else if (Stage == ON_HS)
        T.Ctx->HSSetSamplers(Slot, 1, &State);
    else if (Stage == ON_DS)
        T.Ctx->DSSetSamplers(Slot, 1, &State);
    else
        T.Ctx->PSSetSamplers(Slot, 1, &State);
}

static void SetConstants(Test &T, UINT Stage, UINT Slot, const Vec4 *Data, UINT Count)
{
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Data, Count * sizeof(Vec4));

    if (T.Bad())
        return;
    if (Stage == ON_VS)
        T.Ctx->VSSetConstantBuffers(Slot, 1, &Buffer);
    else if (Stage == ON_HS)
        T.Ctx->HSSetConstantBuffers(Slot, 1, &Buffer);
    else if (Stage == ON_DS)
        T.Ctx->DSSetConstantBuffers(Slot, 1, &Buffer);
    else
        T.Ctx->PSSetConstantBuffers(Slot, 1, &Buffer);
}

/* Bind Count registers whose bytes are First, First + 1, ... and return their colors. */
static void NumberedConstants(Test &T, UINT Stage, UINT Slot, UINT First, UINT Count, UINT *Colors)
{
    Vec4 Data[4];

    for (UINT i = 0; i < Count; ++i)
    {
        const UINT b = First + i * 4;

        Data[i].x = b / 255.0f;
        Data[i].y = (b + 1) / 255.0f;
        Data[i].z = (b + 2) / 255.0f;
        Data[i].w = (b + 3) / 255.0f;
        Colors[i] = PIXEL(b, b + 1, b + 2, b + 3);
    }
    SetConstants(T, Stage, Slot, Data, Count);
}

/* Where the "Fetch(n)" of a case runs. */
enum { HS_POINT = 1, HS_CONSTANT = 2, IN_DS = 4 };

/* Pixel n, in rows of 32, shows Fetch(n). Each control point has one, or each patch. */
static void FetchPixels(Test &T, UINT Where, const char *Body, UINT Count)
{
    static const char Types[] =
        "struct VO { uint id : ID; float f : FACTOR; };\n"
        "struct HO { float4 c : POINT_VALUE; };\n"
        "struct PC { float e[2] : SV_TessFactor; float4 c : PATCH_VALUE; uint n : PATCH; };\n";
    static const char Hull[] =
        "PC Constants(InputPatch<VO, IN> v) {\n"
        "  PC c; c.e[0] = 1; c.e[1] = v[0].f; c.n = v[0].id; c.c = 0;\n"
        "#if WHERE == 2\n  c.c = Fetch(v[0].id);\n#endif\n  return c; }\n"
        "[domain(\"isoline\")] [partitioning(\"integer\")] [outputtopology(\"point\")]\n"
        "[outputcontrolpoints(IN)] [patchconstantfunc(\"Constants\")]\n"
        "HO main(InputPatch<VO, IN> v, uint i : SV_OutputControlPointID) {\n"
        "  HO o; o.c = 0;\n"
        "#if WHERE == 1\n  o.c = Fetch(v[i].id);\n#endif\n  return o; }\n";
    static const char Domain[] =
        "[domain(\"isoline\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<HO, IN> v) {\n"
        "  GO o; uint i = min((uint)(d.x * c.e[1] + 0.5), IN - 1), n = c.n + i;\n"
        "  o.p = Center(n % 32, n / 32); o.c = v[i].c + c.c;\n"
        "#if WHERE == 4\n  o.c = Fetch(n);\n#endif\n  return o; }\n";
    const UINT In = Where == HS_CONSTANT ? 1 : 32;
    char InText[4], WhereText[4];
    D3D_SHADER_MACRO Macros[] = {{"IN", InText}, {"WHERE", WhereText}, {NULL, NULL}};
    char *Source = (char *)T.Memory(strlen(Body) + sizeof(Types) + sizeof(Hull) + sizeof(Domain));

    sprintf(InText, "%u", In);
    sprintf(WhereText, "%u", Where);
    SpanPoints = In;
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);
    T.Vs(Code);
    Vertices(T, Code, Count, In, SpanFactors);
    sprintf(Source, "%s%s%s", Types, Where == IN_DS ? "" : Body, Hull);
    T.Hs(Source, Macros);
    sprintf(Source, "%s%s%s", Types, Where == IN_DS ? Body : "", Domain);
    T.Ds(Source, Macros);
    T.Ps(PsColor);
    T.Topology(PatchList(In));
    T.Draw(Count);
}

static void Resources(Test &T, UINT Where)
{
    /* Constant buffers in the user SGPRs (b0) and in the table, all kinds of views, two
     * samplers, and registers where nothing is bound. */
    static const char Body[] =
        "cbuffer A : register(b0) { float4 a[4]; }; cbuffer B : register(b5) { float4 b[4]; };\n"
        "cbuffer C : register(b13) { float4 c[4]; }; cbuffer None : register(b9) { float4 none; };\n"
        "Texture2D texels : register(t0); Texture2D unbound : register(t1); Buffer<uint4> buf : register(t2);\n"
        "Texture2DArray slices : register(t7); Texture2D pair : register(t15);\n"
        "SamplerState nearest : register(s0); SamplerState smooth : register(s15);\n"
        "float4 Fetch(uint n) {\n"
        "  float4 r = 0; uint w, h, m; pair.GetDimensions(0, w, h, m);\n"
        "  if (n < 4) r = a[n];\n"
        "  else if (n < 8) r = b[n - 4];\n"
        "  else if (n < 12) r = c[n - 8];\n"
        "  else if (n < 16) r = buf.Load(n - 12) / 255.0;\n"
        "  else if (n < 20) r = texels.Load(int3(n - 16, 1, 0));\n"
        "  else if (n < 23) r = slices.Load(int4(n - 20, 3, n - 20, 0));\n"
        "  else if (n == 23) r = pair.SampleLevel(smooth, float2(0.5, 0.5), 0);\n"
        "  else if (n == 24) r = pair.SampleLevel(nearest, float2(0.4, 0.5), 0);\n"
        "  else if (n == 25) r = pair.SampleLevel(nearest, float2(0.6, 0.5), 0);\n"
        "  else if (n == 26) r = Color(w, h, m, 255);\n"
        "  else if (n == 27) r = unbound.Load(int3(0, 0, 0));\n"
        "  else if (n == 28) r = unbound.SampleLevel(smooth, float2(0.5, 0.5), 0);\n"
        "  else if (n == 29) r = none;\n"
        "  return r; }\n";
    static const UINT Pair[2] = {PIXEL(10, 20, 30, 40), PIXEL(20, 40, 60, 80)};
    const UINT Stage = Where == IN_DS ? ON_DS : ON_HS;
    UINT Elements[4 * 4], Texels[4 * 4], Slices[4 * 4 * 3], Colors[12];

    for (UINT i = 0; i < ARRAYSIZE(Elements); ++i)
        Elements[i] = 100 + i;
    for (UINT i = 0; i < ARRAYSIZE(Texels); ++i)
        Texels[i] = PIXEL(120 + i, 1, 2, 3);
    for (UINT i = 0; i < ARRAYSIZE(Slices); ++i)
        Slices[i] = PIXEL(140 + i, 4, 5, 6);
    T.Targets(32, 2);
    NumberedConstants(T, Stage, 0, 20, 4, Colors);
    NumberedConstants(T, Stage, 5, 40, 4, Colors + 4);
    NumberedConstants(T, Stage, 13, 60, 4, Colors + 8);
    SetView(T, Stage, 0, T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 1, D3D11_BIND_SHADER_RESOURCE, Texels, 16)));
    SetView(T, Stage, 2, T.BufferSrv(Elements, sizeof(Elements), DXGI_FORMAT_R32G32B32A32_UINT, 4));
    SetView(T, Stage, 7, T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 3, D3D11_BIND_SHADER_RESOURCE, Slices, 16)));
    SetView(T, Stage, 15, T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, D3D11_BIND_SHADER_RESOURCE, Pair, 8)));
    SetSampler(T, Stage, 0, D3D11_FILTER_MIN_MAG_MIP_POINT);
    SetSampler(T, Stage, 15, D3D11_FILTER_MIN_MAG_MIP_LINEAR);
    FetchPixels(T, Where, Body, 32);

    Pixels Expected = T.Image();
    Expected.Rect(0, 0, 32, 1, 0);
    for (UINT i = 0; i < 12; ++i)
        Expected.At(i, 0) = Colors[i];
    for (UINT i = 0; i < 4; ++i)
    {
        Expected.At(12 + i, 0) = PIXEL(100 + i * 4, 101 + i * 4, 102 + i * 4, 103 + i * 4);
        Expected.At(16 + i, 0) = Texels[4 + i];
    }
    for (UINT i = 0; i < 3; ++i)
        Expected.At(20 + i, 0) = Slices[i * 16 + 12 + i];
    Expected.At(23, 0) = PIXEL(15, 30, 45, 60);
    Expected.At(24, 0) = Pair[0];
    Expected.At(25, 0) = Pair[1];
    Expected.At(26, 0) = PIXEL(2, 1, 1, 255);
    T.Expect(Expected);
}

static void HsResources(Test &T) { Resources(T, HS_POINT); }
static void HsConstantResources(Test &T) { Resources(T, HS_CONSTANT); }
static void DsResources(Test &T) { Resources(T, IN_DS); }

UINT MipSize(UINT Size, UINT Mip) { return Size >> Mip ? Size >> Mip : 1; }

UINT VolumeColor(UINT Volume, UINT Mip, UINT x, UINT y, UINT z)
{
    return PIXEL(1 + Volume * 4 + Mip, z * 64 + y * 8 + x, 90, 255);
}

static UINT TableColor(UINT Slot, UINT Stage) { return PIXEL(Slot, 255 - Slot, 50 + Stage, 255); }

static void AllSlots(Test &T, UINT Where)
{
    /* Every slot of the table. Those with a remainder of 2 stay unbound and read as zero. */
    const UINT Stage = Where == IN_DS ? ON_DS : ON_HS;
    UINT List[128];

    for (UINT i = 0; i < 128; ++i)
        List[i] = i;
    T.Targets(32, 4);
    Pixels Expected = T.Image(0);
    for (UINT i = 0; i < 128; ++i)
    {
        if (i % 5 == 2)
            continue;
        Expected.At(i % 32, i / 32) = TableColor(i, Stage);
        SetView(T, Stage, i, Texel(T, TableColor(i, Stage)));
    }
    FetchPixels(T, Where, FetchSource(T, List, 128, ""), 128);
    T.Expect(Expected);
}

static void HsAllSlots(Test &T) { AllSlots(T, HS_POINT); }
static void HsConstantAllSlots(Test &T) { AllSlots(T, HS_CONSTANT); }
static void DsAllSlots(Test &T) { AllSlots(T, IN_DS); }

/* Every stage runs Fetch(n) of Body for the same Count values of n, which is a multiple
 * of 32, and shows them in its own rows of 32 pixels: VS, HS, DS, PS. */
static void StageRows(Test &T, const char *Body, UINT Count, bool InVs)
{
    static const char Types[] =
        "struct VO { uint id : ID; float f : FACTOR; float4 v : VS_DATA; };\n"
        "struct HO { float4 v : VS_DATA; float4 h : HS_DATA; };\n"
        "struct DO { float4 p : SV_Position; float4 v : VS_DATA; float4 h : HS_DATA; float4 d : DS_DATA; };\n"
        "struct PC { float e[2] : SV_TessFactor; uint n : PATCH; };\n";
    static const char Vertex[] =
        "VO main(uint id : ID, float f : FACTOR) { VO o; o.id = id; o.f = f; o.v = Fetch(id % COUNT); return o; }\n";
    static const char Hull[] =
        "PC Constants(InputPatch<VO, 32> v) { PC c; c.e[0] = 1; c.e[1] = v[0].f; c.n = v[0].id; return c; }\n"
        "[domain(\"isoline\")] [partitioning(\"integer\")] [outputtopology(\"point\")]\n"
        "[outputcontrolpoints(32)] [patchconstantfunc(\"Constants\")]\n"
        "HO main(InputPatch<VO, 32> v, uint i : SV_OutputControlPointID) {\n"
        "  HO o; o.v = v[i].v; o.h = Fetch(v[i].id % COUNT); return o; }\n";
    static const char Domain[] =
        "[domain(\"isoline\")]\n"
        "DO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<HO, 32> v) {\n"
        "  DO o; uint i = (uint)(d.x * 31 + 0.5), n = c.n + i;\n"
        "  o.p = Center(n % 32, n / 32); o.v = v[i].v; o.h = v[i].h; o.d = Fetch(n % COUNT); return o; }\n";
    static const char Pixel[] =
        "float4 main(DO i) : SV_Target {\n"
        "  uint n = (uint)i.p.y * 32 + (uint)i.p.x, stage = n / COUNT; float4 c = Fetch(n % COUNT);\n"
        "  return stage == 0 ? i.v : stage == 1 ? i.h : stage == 2 ? i.d : c; }\n";
    static const char *const Empty = "float4 Fetch(uint n) { return 0; }\n";
    char CountText[8];
    const D3D_SHADER_MACRO Macros[] = {{"COUNT", CountText}, {NULL, NULL}};
    char *Source = (char *)T.Memory(strlen(Body) + 2048);

    sprintf(CountText, "%u", Count);
    sprintf(Source, "%s%s%s", Types, InVs ? Body : Empty, Vertex);
    ID3DBlob *Code = T.Compile("vs_5_0", Source, Macros);
    T.Vs(Code);
    SpanPoints = 32;
    Vertices(T, Code, STAGES * Count, 32, SpanFactors);
    sprintf(Source, "%s%s%s", Types, Body, Hull);
    T.Hs(Source, Macros);
    sprintf(Source, "%s%s%s", Types, Body, Domain);
    T.Ds(Source, Macros);
    sprintf(Source, "#define COUNT %u\n%s%s%s", Count, Types, Body, Pixel);
    T.Ps(Source);
    T.Topology(PatchList(32));
    T.Draw(STAGES * Count);
}

static void StageResources(Test &T)
{
    /* The same registers in all stages, each with other objects. */
    static const char Body[] =
        "cbuffer A : register(b0) { float4 a[4]; }; cbuffer B : register(b13) { float4 b[4]; };\n"
        "Texture2D t0 : register(t0); Texture2D t1 : register(t1); Texture2D pair : register(t2);\n"
        "Texture2D t15 : register(t15); SamplerState s0 : register(s0); SamplerState s15 : register(s15);\n"
        "float4 Fetch(uint n) {\n"
        "  float4 r = 0;\n"
        "  if (n < 4) r = a[n];\n"
        "  else if (n < 8) r = b[n - 4];\n"
        "  else if (n == 8) r = t0.Load(int3(5, 2, 0));\n"
        "  else if (n == 9) r = t1.Load(int3(5, 2, 0));\n"
        "  else if (n == 10) r = t15.Load(int3(5, 2, 0));\n"
        "  else if (n == 11) r = pair.SampleLevel(s0, float2(0.375, 0.5), 0);\n"
        "  else if (n == 12) r = pair.SampleLevel(s15, float2(0.375, 0.5), 0);\n"
        "  return r; }\n";
    /* One view for all stages. A quarter of the way, linear filtering gives 50, 60, 70, 80. */
    static const UINT Pair[2] = {PIXEL(40, 50, 60, 70), PIXEL(80, 90, 100, 110)};
    static const UINT Smooth = PIXEL(50, 60, 70, 80), Slots[] = {0, 1, 15};

    T.Targets(32, STAGES);
    Pixels Expected = T.Image(0);
    ID3D11ShaderResourceView *Shared =
        T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, D3D11_BIND_SHADER_RESOURCE, Pair, 8));
    for (UINT s = 0; s < STAGES; ++s)
    {
        NumberedConstants(T, s, 0, 10 + s * 40, 4, &Expected.At(0, s));
        NumberedConstants(T, s, 13, 30 + s * 40, 4, &Expected.At(4, s));
        for (UINT i = 0; i < ARRAYSIZE(Slots); ++i)
        {
            Expected.At(8 + i, s) = TableColor(Slots[i], s);
            SetView(T, s, Slots[i], Texel(T, TableColor(Slots[i], s)));
        }
        SetView(T, s, 2, Shared);
        SetSampler(T, s, 0, s % 2 ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT);
        SetSampler(T, s, 15, s % 2 ? D3D11_FILTER_MIN_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR);
        Expected.At(11, s) = s % 2 ? Smooth : Pair[0];
        Expected.At(12, s) = s % 2 ? Pair[0] : Smooth;
    }
    StageRows(T, Body, 32, true);
    T.Expect(Expected);
}

/* Up to four mips. Red and green name the volume, the mip and the texel. */
ID3D11ShaderResourceView *MippedVolume(Test &T, UINT Number, UINT Width, UINT Height, UINT Depth, UINT Levels)
{
    D3D11_TEXTURE3D_DESC Desc = {};
    D3D11_SUBRESOURCE_DATA Initial[4] = {};
    ID3D11Texture3D *Volume = NULL;

    for (UINT Mip = 0; Mip < Levels; ++Mip)
    {
        const UINT w = MipSize(Width, Mip), h = MipSize(Height, Mip), d = MipSize(Depth, Mip);
        UINT *Texels = (UINT *)T.Memory(w * h * d * 4);

        if (T.Bad())
            return NULL;
        for (UINT i = 0; i < w * h * d; ++i)
            Texels[i] = VolumeColor(Number, Mip, i % w, i / w % h, i / (w * h));
        Initial[Mip].pSysMem = Texels;
        Initial[Mip].SysMemPitch = w * 4;
        Initial[Mip].SysMemSlicePitch = w * h * 4;
    }
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.Depth = Depth;
    Desc.MipLevels = Levels;
    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (!T.Check(T.Dev->CreateTexture3D(&Desc, Initial, &Volume), "CreateTexture3D"))
        return NULL;
    ID3D11ShaderResourceView *View = T.Srv(Volume);
    Volume->Release();
    return View;
}

/* Neighbours load from different mips. Mip 4 does not exist and reads as zero. */
static const char VolumeBody[] =
    "Texture3D first : register(t3); Texture3D second : register(t9);\n"
    "float4 Fetch(uint n) {\n"
    "  uint m = n % 5; int3 a = int3(n % max(8u >> m, 1), n / 2 % max(4u >> m, 1), n / 4 % max(4u >> m, 1));\n"
    "  int3 b = int3(n % max(4u >> m, 1), n / 2 % max(8u >> m, 1), n / 4 % max(2u >> m, 1));\n"
    "  return n < 20 ? first.Load(int4(a, m)) : second.Load(int4(b, m)); }\n";

static void ExpectVolumes(Pixels &Expected, UINT Row)
{
    for (UINT n = 0; n < 32; ++n)
    {
        const UINT m = n % 5, Second = n >= 20;
        const UINT w = MipSize(Second ? 4 : 8, m), h = MipSize(Second ? 8 : 4, m), d = MipSize(Second ? 2 : 4, m);

        Expected.At(n, Row) = m == 4 ? 0 : VolumeColor(Second, m, n % w, n / 2 % h, n / 4 % d);
    }
}

static void Volumes(Test &T, UINT Where)
{
    const UINT Stage = Where == IN_DS ? ON_DS : ON_HS;

    T.Targets(32, 1);
    SetView(T, Stage, 3, MippedVolume(T, 0, 8, 4, 4));
    SetView(T, Stage, 9, MippedVolume(T, 1, 4, 8, 2));
    FetchPixels(T, Where, VolumeBody, 32);
    Pixels Expected = T.Image();
    ExpectVolumes(Expected, 0);
    T.Expect(Expected);
}

static void HsVolumes(Test &T) { Volumes(T, HS_POINT); }
static void HsConstantVolumes(Test &T) { Volumes(T, HS_CONSTANT); }
static void DsVolumes(Test &T) { Volumes(T, IN_DS); }

/* The same two views in the VS, HS, DS and PS. */
static void StageVolumes(Test &T)
{
    T.Targets(32, STAGES);
    ID3D11ShaderResourceView *First = MippedVolume(T, 0, 8, 4, 4), *Second = MippedVolume(T, 1, 4, 8, 2);
    Pixels Expected = T.Image();
    for (UINT s = 0; s < STAGES; ++s)
    {
        SetView(T, s, 3, First);
        SetView(T, s, 9, Second);
        ExpectVolumes(Expected, s);
    }
    StageRows(T, VolumeBody, 32, true);
    T.Expect(Expected);
}

static void StageAllSlots(Test &T)
{
    /* 384 different textures in one draw: three full tables. */
    UINT List[128];

    for (UINT i = 0; i < 128; ++i)
        List[i] = i;
    T.Targets(32, STAGES * 4);
    Pixels Expected = T.Image(0);
    for (UINT s = ON_HS; s < STAGES; ++s)
        for (UINT i = 0; i < 128; ++i)
        {
            Expected.At(i % 32, s * 4 + i / 32) = TableColor(i, s);
            SetView(T, s, i, Texel(T, TableColor(i, s)));
        }
    StageRows(T, FetchSource(T, List, 128, ""), 128, false);
    T.Expect(Expected);
}

static void Displacement(Test &T)
{
    /* The factors come from a constant buffer in the HS. In the DS a constant buffer places
     * the patches, and a sampled texture moves and colors the points. New objects for each
     * draw, and no texture for the last one. */
    static const char Hull[] =
        TESS_TYPES
        "cbuffer Factors : register(b0) { float4 factors[2]; }; cbuffer Scale : register(b3) { float scale; };\n"
        "PC Constants(InputPatch<VO, 4> v) {\n"
        "  PC c; uint n = v[0].id / 4; float f = factors[n / 4][n % 4] * scale;\n"
        "  [unroll] for (uint k = 0; k < 4; ++k) c.e[k] = f;\n"
        "  c.i[0] = c.i[1] = f; c.patch_number = n; c.prim = 0; return c; }\n"
        "[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"point\")]\n"
        "[outputcontrolpoints(4)] [patchconstantfunc(\"Constants\")]\n"
        "VO main(InputPatch<VO, 4> v, uint i : SV_OutputControlPointID) { return v[i]; }\n";
    static const char Domain[] =
        TESS_TYPES
        "cbuffer Place : register(b0) { float4 origin; float4 stride; };\n"
        "Texture2D map : register(t0); SamplerState nearest : register(s0);\n"
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, 4> v) {\n"
        "  GO o; float2 k = floor(d * 16 + 0.5);\n"
        "  float4 m = map.SampleLevel(nearest, (k + 0.5) / 17, 0);\n"
        "  float2 p = origin.xy + stride.xy * c.patch_number + k * 2 + m.xy;\n"
        "  o.p = Center(p.x, p.y); o.c = Color(c.patch_number + 1, (uint)m.z, (uint)origin.z, 255); return o; }\n";
    static const D3D_SHADER_MACRO Macros[] = {{"DOMAIN", "4"}, {"PLAIN", ""}, {NULL, NULL}};
    static const UINT Factors[8] = {1, 2, 4, 8, 8, 4, 2, 1}; /* Times 1 or 2 */
    const UINT Patches = 6, Draws = 4, Cell = 36;

    T.Targets(Patches * Cell, Draws * Cell);
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);
    T.Vs(Code);
    Vertices(T, Code, Patches * 4, 4, Three);
    T.Hs(Hull, Macros);
    T.Ds(Domain, Macros);
    T.Ps(PsColor);
    T.Topology(PatchList(4));
    SetSampler(T, ON_DS, 0, D3D11_FILTER_MIN_MAG_MIP_POINT);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < Draws; ++n)
    {
        const UINT Scale = 1 + n % 2;
        const Vec4 Place[2] = {{0, (float)(n * Cell), (float)(100 + n), 0}, {(float)Cell, 0, 0, 0}};
        const Vec4 ScaleData = {(float)Scale, 0, 0, 0};
        Vec4 FactorData[2], Map[17 * 17];

        for (UINT i = 0; i < 2; ++i)
        {
            const UINT *f = Factors + (n / 2 * 4 + i * 4) % 8;
            const Vec4 Four = {(float)f[0], (float)f[1], (float)f[2], (float)f[3]};
            FactorData[i] = Four;
        }
        for (UINT i = 0; i < ARRAYSIZE(Map); ++i)
        {
            const Vec4 Texel = {(float)((i * 7 + n) % 3 == 0), (float)((i * 5 + n) % 4 == 0), (float)(i % 251 + 1), 0};
            Map[i] = Texel;
        }
        SetConstants(T, ON_HS, 0, FactorData, 2);
        SetConstants(T, ON_HS, 3, &ScaleData, 1);
        SetConstants(T, ON_DS, 0, Place, 2);
        SetView(T, ON_DS, 0, n == Draws - 1 ? NULL :
                T.Srv(T.Texture(DXGI_FORMAT_R32G32B32A32_FLOAT, 17, 17, 1, D3D11_BIND_SHADER_RESOURCE, Map,
                                17 * sizeof(Vec4))));
        T.Draw(Patches * 4);
        for (UINT p = 0; p < Patches; ++p)
        {
            const UINT Step = 16 / (Factors[(n / 2 * 4 + p) % 8] * Scale);

            for (UINT y = 0; y <= 16; y += Step)
                for (UINT x = 0; x <= 16; x += Step)
                {
                    static const Vec4 Nothing = {0, 0, 0, 0};
                    const Vec4 &m = n == Draws - 1 ? Nothing : Map[y * 17 + x];

                    Expected.At(p * Cell + x * 2 + (UINT)m.x, n * Cell + y * 2 + (UINT)m.y) =
                        PIXEL(p + 1, (UINT)m.z, 100 + n, 255);
                }
        }
    }
    T.Expect(Expected);
}

/* ------------------------------------- geometry shader and stream output -- */

/* Passes a primitive of 2 or 3 points on. With PRIMITIVE, green is SV_PrimitiveID + 1. */
static const char PassGs[] =
    "[maxvertexcount(POINTS)]\n"
    "#if POINTS == 3\n"
    "void main(triangle GO v[3], uint prim : SV_PrimitiveID, inout TriangleStream<GO> s) {\n"
    "#else\n"
    "void main(line GO v[2], uint prim : SV_PrimitiveID, inout LineStream<GO> s) {\n"
    "#endif\n"
    "  [unroll] for (uint k = 0; k < POINTS; ++k) {\n"
    "    GO o = v[k];\n"
    "#if PRIMITIVE\n    o.c.g = ((prim + 1) & 255) / 255.0;\n#endif\n"
    "    s.Append(o); }\n"
    "}\n";

static void PassThrough(Test &T, UINT Points, bool Primitive)
{
    const D3D_SHADER_MACRO Macros[] =
        {{"POINTS", Points == 3 ? "3" : "2"}, {"PRIMITIVE", Primitive ? "1" : "0"}, {NULL, NULL}};

    T.Gs(PassGs, Macros);
}

static void GsFill(Test &T, Shape S, UINT Patches, UINT First, FACTORS Factors, bool Primitive)
{
    /* Two draws. With Primitive, only the geometry shader reads SV_PrimitiveID. */
    T.Targets(S.Columns * S.Cell, (Patches + S.Columns - 1) / S.Columns * S.Cell);
    S.NoPrimitive = Primitive;
    Pipeline(T, S, FillDs, Patches * S.In, Factors);
    PassThrough(T, 3, Primitive);
    T.Draw(First * S.In);
    T.Draw((Patches - First) * S.In, First * S.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < Patches; ++i)
        FillExpected(Expected, S, i, i < First ? i : i - First);
    T.Expect(Expected);
}

static void GsQuad(Test &T) { GsFill(T, Quad, 24, 24, MixedFactors, false); }
static void GsTri(Test &T) { GsFill(T, Tri, 24, 24, MixedFactors, false); }
static void GsPrimitiveId(Test &T) { GsFill(T, Quad, 24, 17, MixedFactors, true); }
static void GsManyPatches(Test &T)
{
    static const Shape S = {4, 4, 4, "\"integer\"", "\"triangle_cw\"", 64, 3, 2.0f};
    GsFill(T, S, 64 * 64, 64 * 63, Three, true);
}

static void GsLines(Test &T) { Isolines(T, true); }

static void GsPoints(Test &T)
{
    /* Every domain point becomes a square of 3 x 3 pixels. */
    static const char Domain[] =
        TESS_TYPES
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n"
        "  GO o; uint n = c.patch_number; float2 k = floor(d * c.e[0] + 0.5);\n"
        "  o.p = Center((n % COLUMNS) * CELL + k.x * 4 + 1, (n / COLUMNS) * CELL + k.y * 4 + 1);\n"
        "  o.c = Color(n + 1, (uint)k.x + 1, (uint)k.y + 1, 255); return o;\n"
        "}\n";
    static const char Geometry[] =
        "[maxvertexcount(4)]\n"
        "void main(point GO v[1], inout TriangleStream<GO> s) {\n"
        "  [unroll] for (uint k = 0; k < 4; ++k) {\n"
        "    GO o = v[0]; o.p.x += (k % 2 ? 3.0 : -3.0) / W; o.p.y += (k / 2 ? -3.0 : 3.0) / H; s.Append(o); }\n"
        "}\n";
    static const Shape S = {4, 4, 4, "\"integer\"", "\"point\"", 4, 20, 16.0f};

    T.Targets(80, 60);
    Pipeline(T, S, Domain, 12 * S.In, [](UINT Patch, UINT) { return Patch % 4 + 1.0f; });
    T.Gs(Geometry);
    T.Draw(12 * S.In);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 12; ++n)
        for (UINT y = 0; y <= n % 4 + 1; ++y)
            for (UINT x = 0; x <= n % 4 + 1; ++x)
                Expected.Rect(n % 4 * 20 + x * 4, n / 4 * 20 + y * 4, 3, 3, PIXEL(n + 1, x + 1, y + 1, 255));
    T.Expect(Expected);
}

static void GsInstances(Test &T)
{
    /* Each of three hardware invocations draws the patches 40 pixels further down. */
    static const char Geometry[] =
        "[instance(3)] [maxvertexcount(3)]\n"
        "void main(triangle GO v[3], uint n : SV_GSInstanceID, inout TriangleStream<GO> s) {\n"
        "  [unroll] for (uint k = 0; k < 3; ++k) {\n"
        "    GO o = v[k]; o.p.y -= n * 80.0 / H; o.c.a = (100 + n) / 255.0; s.Append(o); }\n"
        "}\n";

    T.Targets(120, 120);
    Pipeline(T, Quad, FillDs, 12 * Quad.In, MixedFactors);
    T.Gs(Geometry, NULL, "gs_5_0");
    T.Draw(12 * Quad.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 3; ++i)
        for (UINT n = 0; n < 12; ++n)
            Expected.Rect(n % 6 * 20, i * 40 + n / 6 * 20, 17, 17,
                          (FillColor(Quad, n, n) & 0xffffff) | ((100 + i) << 24));
    T.Expect(Expected);
}

static void GsResources(Test &T)
{
    /* The same registers in HS, DS and GS, each with another object. */
    static const char Hull[] =
        TESS_TYPES
        "cbuffer Factors : register(b0) { float4 factor; }; Texture2D view : register(t0);\n"
        "PC Constants(InputPatch<VO, 4> v) {\n"
        "  PC c; uint n = v[0].id / 4; float f = factor[n % 4];\n"
        "  [unroll] for (uint k = 0; k < 4; ++k) c.e[k] = f;\n"
        "  c.i[0] = c.i[1] = f; c.patch_number = n; c.prim = (uint)(view.Load(int3(5, 2, 0)).r * 255 + 0.5); return c; }\n"
        "[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")]\n"
        "[outputcontrolpoints(4)] [patchconstantfunc(\"Constants\")]\n"
        "VO main(InputPatch<VO, 4> v, uint i : SV_OutputControlPointID) { return v[i]; }\n";
    static const char Domain[] =
        TESS_TYPES
        "cbuffer Place : register(b0) { float4 origin; }; Texture2D view : register(t0);\n"
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, 4> v) {\n"
        "  GO o; uint n = c.patch_number;\n"
        "  o.p = Corner(origin.x + (n % 6) * 20 + d.x * 16, origin.y + (n / 6) * 20 + d.y * 16);\n"
        "  o.c = float4(c.prim / 255.0, view.Load(int3(5, 2, 0)).g, 0, 1); return o; }\n";
    static const char Geometry[] =
        "cbuffer Shift : register(b0) { float4 shift; }; Texture2D view : register(t0);\n"
        "SamplerState nearest : register(s0);\n"
        "[maxvertexcount(3)]\n"
        "void main(triangle GO v[3], inout TriangleStream<GO> s) {\n"
        "  [unroll] for (uint k = 0; k < 3; ++k) {\n"
        "    GO o = v[k]; o.p.xy += shift.xy * float2(2.0 / W, -2.0 / H);\n"
        "    o.c.b = view.SampleLevel(nearest, float2(0.6875, 0.625), 0).b; s.Append(o); }\n"
        "}\n";
    static const D3D_SHADER_MACRO Macros[] = {{"DOMAIN", "4"}, {"PLAIN", ""}, {NULL, NULL}};
    static const Vec4 Factors = {1, 2, 5, 16}, Place = {1, 1, 0, 0}, Shift = {2, 1, 0, 0};
    ID3D11SamplerState *State;
    ID3D11Buffer *Buffer;

    T.Targets(120, 40);
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);
    T.Vs(Code);
    Vertices(T, Code, 12 * 4, 4, Three);
    T.Hs(Hull, Macros);
    T.Ds(Domain, Macros);
    T.Gs(Geometry);
    T.Ps(PsColor);
    T.Topology(PatchList(4));
    SetConstants(T, ON_HS, 0, &Factors, 1);
    SetConstants(T, ON_DS, 0, &Place, 1);
    SetView(T, ON_HS, 0, Texel(T, PIXEL(11, 12, 13, 14)));
    SetView(T, ON_DS, 0, Texel(T, PIXEL(21, 22, 23, 24)));
    ID3D11ShaderResourceView *View = Texel(T, PIXEL(31, 32, 33, 34));
    Buffer = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, &Shift, sizeof(Shift));
    State = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    if (T.Bad())
        return;
    T.Ctx->GSSetConstantBuffers(0, 1, &Buffer);
    T.Ctx->GSSetShaderResources(0, 1, &View);
    T.Ctx->GSSetSamplers(0, 1, &State);
    T.Draw(12 * 4);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 12; ++n)
        Expected.Rect(n % 6 * 20 + 3, n / 6 * 20 + 2, 16, 16, PIXEL(11, 22, 33, 255));
    T.Expect(Expected);
}

static void GsIndexedInstanced(Test &T)
{
    DrawKind(T, INDEXED, DXGI_FORMAT_R16_UINT, 7, 5, BASE_16, 3, 0, true);
}
static void GsIndexedIndirect(Test &T)
{
    DrawKind(T, INDEXED | INDIRECT, DXGI_FORMAT_R32_UINT, 7, 5, BASE_32, 3, 0, true);
}
static void GsSmallInstances(Test &T) { SmallInstances(T, false, true); }

/* What the domain shader gives to the buffers: the patch, SV_PrimitiveID, the last vertex
 * and a mark for the point; the point in the grid of the patch; and a mix of both. */
#define SO_TYPES \
    "struct SOUT { float4 p : SV_Position; nointerpolation uint4 tag : TAG;\n" \
    "  nointerpolation uint2 k : GRID; nointerpolation uint4 mix : MIX; };\n"
#define SO_DOMAIN \
    TESS_TYPES SO_TYPES \
    "#if CONSTANTS\ncbuffer Place : register(b0) { float4 add; };\n#endif\n" \
    "[domain(\"quad\")]\n" \
    "SOUT main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, OUT> v) {\n" \
    "  SOUT o; uint n = c.patch_number;\n" \
    "  o.p = Corner((n % COLUMNS) * CELL + d.x * SIZE, (n / COLUMNS) * CELL + d.y * SIZE);\n" \
    "  o.k = (uint2)(d * c.e[0] + 0.5); o.tag = uint4(n, c.prim, v[OUT - 1].id, o.k.y * 16 + o.k.x);\n" \
    "#if CONSTANTS\n  o.tag.z += (uint)add.x;\n#endif\n" \
    "  o.mix = o.tag.wzyx * 3 + 1000; return o; }\n"
static const char SoDs[] = "#define CONSTANTS 0\n" SO_DOMAIN;
static const char SoConstantDs[] = "#define CONSTANTS 1\n" SO_DOMAIN;
/* The same through a geometry shader, which adds SV_PrimitiveID. */
static const char SoGs[] =
    SO_TYPES
    "#if CONSTANTS\ncbuffer Place : register(b0) { float4 add; };\n#endif\n"
    "[maxvertexcount(3)]\n"
    "void main(triangle SOUT v[3], uint prim : SV_PrimitiveID, inout TriangleStream<SOUT> s) {\n"
    "  [unroll] for (uint k = 0; k < 3; ++k) {\n"
    "    SOUT o = v[k]; o.tag.y += prim; o.mix.z += prim * 3;\n"
    "#if CONSTANTS\n    o.tag.z += (uint)add.x; o.mix.y += (uint)add.x * 3;\n#endif\n"
    "    s.Append(o); }\n"
    "}\n";
static const char SoPs[] =
    SO_TYPES
    "float4 main(SOUT i) : SV_Target { return Color((i.tag.x + 1) & 255, (i.tag.y + 1) & 255, i.tag.z & 255, 255); }\n";

enum
{
    SO_GS = 1 << 0,             /* The geometry shader writes the buffers. */
    SO_POINTS = 1 << 1,         /* The tessellator makes points, not triangles. */
    SO_RASTER = 1 << 2,
    SO_FOUR = 1 << 3,           /* Four buffers with their own offsets. */
    SO_CONSTANTS = 1 << 4,
    SO_INSTANCED = 1 << 5,
    SO_INDIRECT = 1 << 6,
};
enum { SO_FACTOR = 3 };

/* One written vertex, collected from all buffers. */
struct Written
{
    UINT Tag[4], Grid[2], Mix[4];
};

/* Bind shaders for the shape S, which has uniform factors. */
static void SoPipeline(Test &T, Shape S, UINT Flags, UINT Vertices, FACTORS Factors,
                       const D3D11_SO_DECLARATION_ENTRY *Entries, UINT Count, const UINT *Strides, UINT StrideCount)
{
    const D3D_SHADER_MACRO Macros[] = {{"CONSTANTS", Flags & SO_CONSTANTS ? "1" : "0"}, {NULL, NULL}};
    ID3DBlob *Code = T.Compile("vs_5_0", TessVs);

    S.NoPrimitive = (Flags & SO_GS) != 0;
    if (Flags & SO_POINTS)
        S.Output = "\"point\"";
    T.Vs(Code);
    ::Vertices(T, Code, Vertices, S.In, Factors);
    Code = HullAndDomain(T, S, Flags & SO_CONSTANTS ? SoConstantDs : SoDs);
    if (Flags & SO_GS)
        Code = T.Compile("gs_5_0", SoGs, Macros);
    T.Gs(Code, Entries, Count, Strides, StrideCount);
    if (Flags & SO_RASTER)
        T.Ps(SoPs);
}

/* The points or triangles of a patch may have any order, but the patches do not. */
static void CheckWritten(Test &T, const Written *Got, UINT Vertices, UINT Patch, UINT Primitive, UINT Add)
{
    bool Seen[SO_FACTOR + 1][SO_FACTOR + 1] = {};
    int Area = 0;

    for (UINT i = 0; i < Vertices && !T.Bad(); ++i)
    {
        const Written &v = Got[i];
        const UINT x = v.Grid[0], y = v.Grid[1];
        const UINT Tag[4] = {Patch, Primitive, Patch * 4 + 3 + Add, y * 16 + x};

        for (UINT c = 0; c < 4; ++c)
            if (v.Tag[c] != Tag[c] || v.Mix[c] != Tag[3 - c] * 3 + 1000 || x > SO_FACTOR || y > SO_FACTOR)
            {
                T.Fail("patch %u vertex %u: grid %x,%x tag %x %x %x %x mix %x %x %x %x, expected tag %x %x %x",
                       Patch, i, x, y, v.Tag[0], v.Tag[1], v.Tag[2], v.Tag[3],
                       v.Mix[0], v.Mix[1], v.Mix[2], v.Mix[3], Tag[0], Tag[1], Tag[2]);
                return;
            }
        if (Vertices == (SO_FACTOR + 1) * (SO_FACTOR + 1))
        {
            if (Seen[y][x])
                T.Fail("patch %u: point %u,%u is there twice", Patch, x, y);
            Seen[y][x] = true;
        }
        else if (i % 3 == 2)
        {
            /* Clockwise, with Y down; all triangles together fill the patch. */
            const UINT *a = Got[i - 2].Grid, *b = Got[i - 1].Grid;
            const int Twice = (int)(b[0] - a[0]) * (int)(y - a[1]) - (int)(x - a[0]) * (int)(b[1] - a[1]);

            if (Twice <= 0)
                T.Fail("patch %u triangle %u: winding or area is wrong (%d)", Patch, i / 3, Twice);
            Area += Twice;
        }
    }
    if (!T.Bad() && Vertices % 3 == 0 && Area != 2 * SO_FACTOR * SO_FACTOR)
        T.Fail("patch %u: area %d, expected %d", Patch, Area, 2 * SO_FACTOR * SO_FACTOR);
}

static void StreamOutput(Test &T, UINT Flags)
{
    static const D3D11_SO_DECLARATION_ENTRY One[] = {{0, "TAG", 0, 0, 4, 0}, {0, "GRID", 0, 0, 2, 0}, {0, "MIX", 0, 0, 4, 0}};
    static const D3D11_SO_DECLARATION_ENTRY Four[] =
        {{0, "TAG", 0, 0, 1, 0}, {0, "GRID", 0, 0, 2, 1}, {0, "TAG", 0, 1, 3, 2}, {0, "MIX", 0, 0, 4, 3}};
    static const UINT OneStride[] = {40}, FourStrides[] = {4, 8, 12, 16};
    static const UINT Offsets[] = {16, 8, 12, 4};
    const bool Split = (Flags & SO_FOUR) != 0;
    const UINT *Strides = Split ? FourStrides : OneStride;
    const UINT Buffers = Split ? 4 : 1, Instances = Flags & SO_INSTANCED ? 3 : 1;
    const UINT Points = Flags & SO_POINTS ? (SO_FACTOR + 1) * (SO_FACTOR + 1) : 2 * SO_FACTOR * SO_FACTOR * 3;
    /* The second draw appends, and its SV_PrimitiveID starts again. */
    const UINT Draws[2] = {14, 10}, Patches = 24, Vertices = Patches * Instances * Points;
    const UINT Add = Flags & SO_CONSTANTS ? 500 + (Flags & SO_GS ? 7000 : 0) : 0;
    ID3D11Buffer *Targets[4] = {};
    const UINT *Got[4] = {};
    Written *All = (Written *)T.Memory(Vertices * sizeof(*All));

    if (Flags & SO_RASTER)
        T.Targets(Quad.Columns * Quad.Cell, Patches / Quad.Columns * Quad.Cell);
    SoPipeline(T, Quad, Flags, Patches * 4, Three, Split ? Four : One, Split ? 4 : 3, Strides, Buffers);
    if (Flags & SO_CONSTANTS)
    {
        const Vec4 DsAdd = {500, 0, 0, 0}, GsAdd = {7000, 0, 0, 0};
        ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, &GsAdd, sizeof(GsAdd));

        SetConstants(T, ON_DS, 0, &DsAdd, 1);
        if (!T.Bad())
            T.Ctx->GSSetConstantBuffers(0, 1, &Buffer);
    }
    for (UINT b = 0; b < Buffers; ++b)
        Targets[b] = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Offsets[b] + Vertices * Strides[b] + 32);
    if (T.Bad())
        return;
    T.Ctx->SOSetTargets(Buffers, Targets, Offsets);
    for (UINT i = 0; i < 2; ++i)
    {
        const DrawArguments A = {Draws[i] * 4, Instances, i ? Draws[0] * 4 : 0, 0, 0};
        DrawAs(T, Flags & SO_INDIRECT ? INDIRECT : DIRECT, A);
    }
    T.Ctx->SOSetTargets(0, NULL, NULL);

    for (UINT b = 0; b < Buffers; ++b)
    {
        const UINT Used = (Offsets[b] + Vertices * Strides[b]) / 4, First = Offsets[b] / 4;

        Got[b] = T.ReadBuffer(Targets[b], Used * 4 + 32);
        if (T.Bad())
            return;
        for (UINT i = 0; i < Used + 8; ++i)
            if ((i < First || i >= Used) && Got[b][i] != FILL)
            {
                T.Fail("buffer %u: word %u outside the vertices is %x", b, i, Got[b][i]);
                return;
            }
        Got[b] += First;
    }
    for (UINT i = 0; i < Vertices; ++i)
    {
        Written &v = All[i];

        if (!Split)
        {
            memcpy(&v, Got[0] + i * 10, sizeof(v));
            continue;
        }
        v.Tag[0] = Got[0][i];
        memcpy(v.Grid, Got[1] + i * 2, 8);
        memcpy(v.Tag + 1, Got[2] + i * 3, 12);
        memcpy(v.Mix, Got[3] + i * 4, 16);
    }
    for (UINT i = 0, First = 0; i < 2; First += Draws[i++])
        for (UINT Instance = 0; Instance < Instances; ++Instance)
            for (UINT n = 0; n < Draws[i]; ++n, All += Points)
                CheckWritten(T, All, Points, First + n, n, Add);
    if (!(Flags & SO_RASTER) || T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT n = 0; n < Patches; ++n)
        FillExpected(Expected, Quad, n, n < Draws[0] ? n : n - Draws[0]);
    T.Expect(Expected);
}

static void SoDsPoints(Test &T) { StreamOutput(T, SO_POINTS); }
static void SoDsTriangles(Test &T) { StreamOutput(T, 0); }
static void SoDsRaster(Test &T) { StreamOutput(T, SO_RASTER); }
static void SoDsFour(Test &T) { StreamOutput(T, SO_FOUR); }
static void SoDsInstanced(Test &T) { StreamOutput(T, SO_INSTANCED); }
static void SoDsIndirect(Test &T) { StreamOutput(T, SO_INSTANCED | SO_INDIRECT); }
static void SoDsConstants(Test &T) { StreamOutput(T, SO_CONSTANTS); }
static void SoGsTriangles(Test &T) { StreamOutput(T, SO_GS); }
static void SoGsRaster(Test &T) { StreamOutput(T, SO_GS | SO_RASTER); }
static void SoGsFour(Test &T) { StreamOutput(T, SO_GS | SO_FOUR); }
static void SoGsInstanced(Test &T) { StreamOutput(T, SO_GS | SO_INSTANCED); }
static void SoGsConstants(Test &T) { StreamOutput(T, SO_GS | SO_CONSTANTS); }

/* Two draws with 16 and 8 triangles. The buffer has room for Capacity of them. */
static void SoCounters(Test &T, UINT Flags, UINT Capacity)
{
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "TAG", 0, 0, 2, 0}};
    static const UINT Stride = 8, Offset = 0;
    D3D11_QUERY_DATA_SO_STATISTICS Data = {~0ULL, ~0ULL};
    BOOL Overflow = 0x55;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Capacity * 3 * Stride);
    ID3D11Query *Statistics = T.Query(D3D11_QUERY_SO_STATISTICS);
    ID3D11Query *Predicate = T.Query(D3D11_QUERY_SO_OVERFLOW_PREDICATE);

    SoPipeline(T, Quad, Flags, 3 * 4, Two, Entry, 1, &Stride, 1);
    if (T.Bad())
        return;
    T.Ctx->SOSetTargets(1, &Buffer, &Offset);
    T.Ctx->Begin(Statistics);
    T.Ctx->Begin(Predicate);
    T.Draw(2 * 4);
    T.Draw(4, 2 * 4);
    T.Ctx->End(Predicate);
    T.Ctx->End(Statistics);
    T.Ctx->SOSetTargets(0, NULL, NULL);
    if (T.Data(Statistics, &Data, sizeof(Data)) &&
        (Data.NumPrimitivesWritten != Smaller(Capacity, 24) || Data.PrimitivesStorageNeeded != 24))
        T.Fail("SO_STATISTICS: written %I64u needed %I64u, expected %u and 24",
               Data.NumPrimitivesWritten, Data.PrimitivesStorageNeeded, Smaller(Capacity, 24));
    if (T.Data(Predicate, &Overflow, sizeof(Overflow)) && Overflow != (Capacity < 24))
        T.Fail("overflow predicate is %d, expected %d", Overflow, Capacity < 24);
}

static void SoDsStatistics(Test &T) { SoCounters(T, 0, 24); }
static void SoDsOverflow(Test &T) { SoCounters(T, 0, 21); }
static void SoGsStatistics(Test &T) { SoCounters(T, SO_GS, 24); }
static void SoGsOverflow(Test &T) { SoCounters(T, SO_GS, 21); }

static void GsAlternating(Test &T)
{
    /* Patches alone, with a geometry shader and with stream output, and triangles alone
     * and with the geometry shader, take turns. */
    static const char Source[] =
        "struct VO { float4 p : SV_Position; float4 c : COLOR; uint id : ID; float f : FACTOR; };\n"
        "VO main(uint id : ID, float f : FACTOR) {\n"
        "  VO o; uint n = id / 6, k = id % 6; float2 q;\n"
        "  q.x = k == 1 || k == 2 || k == 4; q.y = k == 2 || k == 4 || k == 5;\n"
        "  o.id = id; o.f = f; o.p = Corner((n % 6) * 20 + q.x * 17, (n / 6) * 20 + q.y * 17);\n"
        "  o.c = Color(n + 1, 77, 0, 255); return o; }\n";
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "COLOR", 0, 0, 1, 0}};
    static const UINT Stride = 4, Offset = 0;
    const UINT Vertices = 30 / 5 * 6;   /* Two triangles for each square of factor 1 */
    ID3D11GeometryShader *Pass, *Out;
    ID3D11HullShader *Hull;
    ID3D11DomainShader *Domain;
    Shape S = Quad;

    S.In = S.Out = 6;
    S.Plain = "float4 p : SV_Position; float4 c : COLOR;";
    T.Targets(120, 100);
    ID3DBlob *Code = T.Compile("vs_5_0", Source);
    T.Vs(Code);
    ::Vertices(T, Code, 30 * 6, 6, [](UINT, UINT) { return 1.0f; });
    T.Ps(PsColor);
    Code = HullAndDomain(T, S, FillDs);
    PassThrough(T, 3, false);
    if (T.Bad())
        return;
    T.Ctx->GSGetShader(&Pass, NULL, NULL);
    Pass->Release();        /* The test keeps them. */
    T.Gs(Code, Entry, 1, &Stride, 1);
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Vertices * 4 + 16);
    if (T.Bad())
        return;
    T.Ctx->GSGetShader(&Out, NULL, NULL);
    T.Ctx->HSGetShader(&Hull, NULL, NULL);
    T.Ctx->DSGetShader(&Domain, NULL, NULL);
    Out->Release();
    Hull->Release();
    Domain->Release();
    T.Ctx->SOSetTargets(1, &Buffer, &Offset);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 30; ++n)
    {
        const UINT Kind = n * 7 % 5;       /* Every kind six times */
        const bool Tess = Kind < 3;

        T.Ctx->HSSetShader(Tess ? Hull : NULL, NULL, 0);
        T.Ctx->DSSetShader(Tess ? Domain : NULL, NULL, 0);
        T.Ctx->GSSetShader(Kind == 1 || Kind == 4 ? Pass : Kind == 2 ? Out : NULL, NULL, 0);
        T.Topology(Tess ? PatchList(6) : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        T.Draw(6, n * 6);
        if (Tess)
            FillExpected(Expected, S, n, 0);
        else
            Expected.Rect(n % 6 * 20, n / 6 * 20, 17, 17, PIXEL(n + 1, 77, 0, 255));
    }
    T.Ctx->SOSetTargets(0, NULL, NULL);
    T.Expect(Expected);
    const UINT *Got = T.ReadBuffer(Buffer, Vertices * 4 + 16);
    if (T.Bad())
        return;
    for (UINT n = 0, i = 0; n < 30; ++n)
        for (UINT k = 0; n * 7 % 5 == 2 && k < 6; ++k, ++i)
        {
            float Red;

            memcpy(&Red, &Got[i], sizeof(Red));
            if (!(Red * 255 > n + 0.9f && Red * 255 < n + 1.1f))
                T.Fail("buffer word %u is %x, expected %u / 255", i, Got[i], n + 1);
        }
    if (Got[Vertices] != FILL)
        T.Fail("the buffer has more than %u vertices", Vertices);
}

/* ------------------------------------------------------ output merger -- */

static const char TargetsPs[] =
    "struct PO { float4 c[8] : SV_Target; };\n"
    "PO main(float4 p : SV_Position, float4 c : COLOR) {\n"
    "  PO o; [unroll] for (uint i = 0; i < 8; ++i) o.c[i] = float4(c.xyz, (200 + i) / 255.0); return o;\n"
    "}\n";

/* Two draws into eight targets, then one into the first target alone. */
static void ManyTargets(Test &T, bool Geometry)
{
    const Shape S = Quad;
    ID3D11RenderTargetView *First;

    T.Targets(120, 80, 8);
    Pipeline(T, S, FillDs, 24 * S.In, MixedFactors);
    T.Ps(TargetsPs);
    if (Geometry)
        PassThrough(T, 3, false);
    T.Draw(7 * S.In);
    T.Draw(9 * S.In, 7 * S.In);
    First = T.TargetView(0);
    if (!T.Bad())
        T.Ctx->OMSetRenderTargets(1, &First, NULL);
    T.Draw(8 * S.In, 16 * S.In);
    for (UINT i = 0; i < 8 && !T.Bad(); ++i)
    {
        Pixels Expected = T.Image();

        for (UINT n = 0; n < (i ? 16U : 24U); ++n)
            FillExpected(Expected, S, n, n < 7 ? n : n < 16 ? n - 7 : n - 16);
        for (UINT k = 0; k < T.W * T.H; ++k)
            if (Expected.Data[k] != CLEAR)
                Expected.Data[k] = (Expected.Data[k] & 0xffffff) | (200 + i) << 24;
        T.Expect(Expected, i);
    }
}

static void MultipleTargets(Test &T) { ManyTargets(T, false); }
static void GsMultipleTargets(Test &T) { ManyTargets(T, true); }

/* The shapes end at pixel edges, so all samples of a pixel are equal. */
static void Multisampled(Test &T)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    ID3D11Texture2D *Color = NULL;
    ID3D11RenderTargetView *View;
    UINT Levels = 0;
    const float Clear[4] = {64 / 255.0f, 64 / 255.0f, 64 / 255.0f, 64 / 255.0f};

    T.Targets(120, 80);
    if (T.Bad())
        return;
    T.Dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &Levels);
    if (!Levels)
        return T.Skip("the driver reports no 4x R8G8B8A8_UNORM");
    Desc.Width = T.W;
    Desc.Height = T.H;
    Desc.MipLevels = Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.SampleDesc.Count = 4;
    Desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Color), "CreateTexture2D, 4 samples"))
        return;
    View = T.Rtv(Color);
    if (!T.Bad())
    {
        T.Ctx->ClearRenderTargetView(View, Clear);
        T.Ctx->OMSetRenderTargets(1, &View, NULL);
    }
    Pipeline(T, Quad, FillDs, 24 * Quad.In, MixedFactors);
    T.Draw(24 * Quad.In);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 24; ++i)
        FillExpected(Expected, Quad, i, i);
    if (!T.Bad())
        T.Ctx->ResolveSubresource(T.Target(0), 0, Color, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
    Color->Release();
    T.Expect(Expected);
}

/* An occlusion predicate of a tessellated draw decides about later ones. */
static void Predicated(Test &T)
{
    static const UINT Quads = 6;
    ID3D11Predicate *Predicates[2] = {};
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};

    T.Targets(120, 80);
    Pipeline(T, Quad, FillDs, 24 * Quad.In, MixedFactors);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 2 && !T.Bad(); ++i)
    {
        /* The second one draws nothing. */
        if (!T.Check(T.Dev->CreatePredicate(&Desc, &Predicates[i]), "CreatePredicate"))
            break;
        T.Ctx->Begin(Predicates[i]);
        if (i == 0)
            T.Draw(Quads * Quad.In);
        T.Ctx->End(Predicates[i]);
        BOOL Visible = 2;
        if (!T.Data(Predicates[i], &Visible, sizeof(Visible)))
            break;
        if (Visible != (i == 0))
            T.Fail("the predicate of draw %u is %d", i, Visible);
    }
    if (!T.Bad())
    {
        for (UINT i = 0; i < 3; ++i)
        {
            /* Drawn, skipped, drawn again without the predicate. */
            T.Ctx->SetPredication(i < 2 ? Predicates[i] : NULL, FALSE);
            T.Draw(Quads * Quad.In, (i + 1) * Quads * Quad.In);
        }
        for (UINT n = 0; n < 24; ++n)
            if (n / Quads != 2)
                FillExpected(Expected, Quad, n, n % Quads);
    }
    for (UINT i = 0; i < 2; ++i)
        if (Predicates[i])
            Predicates[i]->Release();
    T.Expect(Expected);
}

/* Every pixel counts itself in a raw buffer and names its patch in a typed one. */
static void PixelUavs(Test &T)
{
    enum { PIXELS = 120 * 80, WORDS = 32 };
    UINT Zeros[WORDS] = {}, Counts[WORDS] = {};
    UINT *Names = (UINT *)T.Memory(PIXELS * sizeof(UINT));
    ID3D11UnorderedAccessView *Views[2];
    ID3D11RenderTargetView *Target;

    T.Targets(120, 80);
    Pipeline(T, Quad, FillDs, 24 * Quad.In, MixedFactors);
    T.Ps("RWByteAddressBuffer Counts : register(u1);\n"
         "RWBuffer<uint> Names : register(u2);\n"
         "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target {\n"
         "  uint n = (uint)(c.r * 255 + 0.5);\n"
         "  Counts.InterlockedAdd(n * 4, 1);\n"
         "  Names[(uint)p.y * 120 + (uint)p.x] = n * 3 + 1;\n"
         "  return c; }\n", "ps_5_0");
    ID3D11Buffer *Count = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Zeros, sizeof(Zeros),
                                   D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
    ID3D11Buffer *Name = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, PIXELS * sizeof(UINT));
    Views[0] = T.BufferUav(Count, DXGI_FORMAT_R32_TYPELESS, WORDS, D3D11_BUFFER_UAV_FLAG_RAW);
    Views[1] = T.BufferUav(Name, DXGI_FORMAT_R32_UINT, PIXELS);
    Target = T.TargetView(0);
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargetsAndUnorderedAccessViews(1, &Target, NULL, 1, 2, Views, NULL);
    T.Draw(9 * Quad.In);
    T.Draw(15 * Quad.In, 9 * Quad.In);
    T.Ctx->OMSetRenderTargets(1, &Target, NULL);

    Pixels Expected = T.Image();
    for (UINT i = 0; i < PIXELS; ++i)
        Names[i] = FILL;
    for (UINT n = 0; n < 24; ++n)
    {
        FillExpected(Expected, Quad, n, n < 9 ? n : n - 9);
        Counts[n + 1] = 17 * 17;
        for (UINT k = 0; k < 17 * 17; ++k)
            Names[(n / 6 * 20 + k / 17) * 120 + n % 6 * 20 + k % 17] = (n + 1) * 3 + 1;
    }
    T.ExpectWords("pixels per patch", Count, Counts, WORDS);
    T.ExpectWords("patch of a pixel", Name, Names, PIXELS);
    T.Expect(Expected);
}

/* ------------------------------------------------------------ DrawAuto -- */

/* The vertex shader alone writes the control points of 17 patches and three more vertices,
 * in two draws. Then DrawAuto takes them as patches, from patch Skipped on. */
static void AutoPatches(Test &T, UINT Skipped)
{
    static const char Source[] =
        "struct VO { float4 p : SV_Position; uint id : ID; float f : FACTOR; };\n"
        "VO main(uint id : ID, float f : FACTOR) { VO o; o.p = 0; o.id = id; o.f = f; return o; }\n";
    static const D3D11_SO_DECLARATION_ENTRY Entries[] = {{0, "ID", 0, 0, 1, 0}, {0, "FACTOR", 0, 0, 1, 0}};
    static const UINT Stride = sizeof(Vertex), Zero = 0, Append = ~0U;
    const Shape S = Quad;
    const UINT Patches = 17, Vertex0 = Skipped * S.In * Stride;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER, 24 * S.In * Stride);
    ID3DBlob *Code = T.Compile("vs_5_0", Source);

    T.Targets(120, 80);
    T.Vs(Code);
    Vertices(T, Code, 24 * S.In, S.In, MixedFactors);
    T.Gs(Code, Entries, ARRAYSIZE(Entries), &Stride, 1);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return;
    T.Ctx->SOSetTargets(1, &Buffer, &Zero);
    T.Draw(5 * S.In + 1);
    T.Ctx->SOSetTargets(0, NULL, NULL);
    T.Ctx->SOSetTargets(1, &Buffer, &Append);
    T.Draw((Patches - 5) * S.In + 2, 5 * S.In + 1);
    T.Ctx->SOSetTargets(0, NULL, NULL);
    T.Ctx->GSSetShader(NULL, NULL, 0);

    Pipeline(T, S, FillDs, S.In, MixedFactors);
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Vertex0);
    T.Ctx->DrawAuto();
    Pixels Expected = T.Image();
    for (UINT n = Skipped; n < Patches; ++n)
        FillExpected(Expected, S, n, n - Skipped);
    T.Expect(Expected);
}

static void DrawAuto(Test &T) { AutoPatches(T, 0); }
static void DrawAutoOffset(Test &T) { AutoPatches(T, 3); }

/* --------------------------------------------------------- many registers -- */

/* 800 values in one stage and 8 in the others: VS, both functions of the HS, DS. Then 800 in all.
 * The time goes into compiling the shaders, about half a second for 100 values. */
static void ScratchStages(Test &T, UINT First, UINT Last)
{
    static const char Types[] =
        "struct VO { uint v : V; uint id : ID; };\n"
        "struct PC { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; uint v : SUM; uint n : NUMBER; };\n";
    static const char Vs[] =
        "VO main(uint id : ID) { VO o; o.id = id; o.v = Many(id + 1); return o; }\n";
    static const char Hs[] =
        "PC Constants(InputPatch<VO, 4> v) {\n"
        "  PC c; c.e[0] = c.e[1] = c.e[2] = c.e[3] = c.i[0] = c.i[1] = 2; c.n = v[0].id / 4;\n"
        "  c.v = Many(v[0].v ^ v[3].v); return c; }\n"
        "[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")]\n"
        "[outputcontrolpoints(4)] [patchconstantfunc(\"Constants\")]\n"
        "VO main(InputPatch<VO, 4> v, uint i : SV_OutputControlPointID) {\n"
        "  VO o = v[i]; o.v = Many(v[i].v + i); return o; }\n";
    static const char Ds[] =
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, 4> v) {\n"
        "  GO o; o.p = Corner((c.n % 8 + d.x) * 4, (c.n / 8 + d.y) * 4);\n"
        "  uint r = Many(c.v ^ v[1].v ^ v[2].v); o.c = Color(r & 255, r >> 8 & 255, r >> 16 & 255, r >> 24);\n"
        "  return o; }\n";
    static const D3D11_INPUT_ELEMENT_DESC Element = VertexElements[0];
    const UINT Patches = 16; /* two rows of a target for each draw */
    char *Text[3];

    T.Targets(32, 32);
    T.Ps(PsColor);
    T.Topology(PatchList(4));
    Pixels Expected = T.Image();
    for (UINT Stage = First; Stage <= Last && !T.Bad(); ++Stage)
    {
        const char *const Tails[] = {Vs, Hs, Ds};
        UINT Counts[3];

        for (UINT i = 0; i < 3; ++i)
        {
            Text[i] = (char *)T.Memory(sizeof(Types) + sizeof(Hs));
            sprintf(Text[i], "%s%s", Types, Tails[i]);
            Counts[i] = Stage == i || Stage == 3 ? 800 : 8;
            Text[i] = ManySource(T, Counts[i], Text[i]);
        }
        ID3DBlob *Code = T.Compile("vs_5_0", Text[0]);
        T.Vs(Code);
        T.Hs(Text[1]);
        T.Ds(Text[2]);
        if (Stage == First)
            Vertices(T, Code, 4 * Patches * 4, 4, Two, &Element, 1);
        T.Draw(4 * Patches, Stage * 4 * Patches);
        for (UINT n = Stage * Patches; n < (Stage + 1) * Patches; ++n)
        {
            UINT v[4], r;

            for (UINT i = 0; i < 4; ++i)
                v[i] = Many(n * 4 + i + 1, Counts[0]);
            r = Many(v[0] ^ v[3], Counts[1]) ^ Many(v[1] + 1, Counts[1]) ^ Many(v[2] + 2, Counts[1]);
            Expected.Rect(n % 8 * 4, n / 8 * 4, 4, 4, Many(r, Counts[2]));
        }
    }
    T.Expect(Expected);
}

static void Scratch(Test &T) { ScratchStages(T, 0, 3); }
static void ScratchVs(Test &T) { ScratchStages(T, 0, 0); }
static void ScratchHs(Test &T) { ScratchStages(T, 1, 1); }
static void ScratchDs(Test &T) { ScratchStages(T, 2, 2); }

/* 64 draws of one hull shader, so that its waves come to every compute unit. The hardware
 * runs the hull shader on the compute unit of the vertex shader and cannot move it. */
static void HullWaves(Test &T, const char *Function, UINT (*Value)(UINT, UINT), UINT Count)
{
    static const char Types[] =
        "struct VO { uint v : V; };\n"
        "struct PC { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; uint n : NUMBER; };\n";
    static const char Vs[] = "struct VO { uint v : V; }; VO main(uint id : ID) { VO o; o.v = id + 1; return o; }\n";
    static const char Hs[] =
        "PC Constants(InputPatch<VO, 4> v) {\n"
        "  PC c; c.e[0] = c.e[1] = c.e[2] = c.e[3] = c.i[0] = c.i[1] = 2; c.n = (v[0].v - 1) / 4; return c; }\n"
        "[domain(\"quad\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")]\n"
        "[outputcontrolpoints(4)] [patchconstantfunc(\"Constants\")]\n"
        "VO main(InputPatch<VO, 4> v, uint i : SV_OutputControlPointID) {\n"
        "  VO o; o.v = %s(v[i].v); return o; }\n";
    static const char Ds[] =
        "[domain(\"quad\")]\n"
        "GO main(PC c, float2 d : SV_DomainLocation, const OutputPatch<VO, 4> v) {\n"
        "  GO o; o.p = Corner((c.n % 8 + d.x) * 4, (c.n / 8 + d.y) * 4);\n"
        "  uint r = v[0].v ^ v[1].v ^ v[2].v ^ v[3].v;\n"
        "  o.c = Color(r & 255, r >> 8 & 255, r >> 16 & 255, r >> 24); return o; }\n";
    static const D3D11_INPUT_ELEMENT_DESC Element = VertexElements[0];
    const UINT Patches = 16;
    char *HsText = (char *)T.Memory(sizeof(Types) + sizeof(Hs) + 16);
    char *DsText = (char *)T.Memory(sizeof(Types) + sizeof(Ds));

    strcpy(HsText, Types);
    sprintf(HsText + strlen(HsText), Hs, Function);
    sprintf(DsText, "%s%s", Types, Ds);
    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_5_0", Vs);
    T.Vs(Code);
    T.Hs(ManySource(T, Count, HsText));
    T.Ds(DsText);
    T.Ps(PsColor);
    Vertices(T, Code, 4 * Patches * 4, 4, Two, &Element, 1);
    T.Topology(PatchList(4));
    for (UINT i = 0; i < 64 && !T.Bad(); ++i)
        T.Draw(4 * Patches, i % 4 * 4 * Patches);
    if (T.Bad())
        return;
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 4 * Patches; ++n)
        Expected.Rect(n % 8 * 4, n / 8 * 4, 4, 4, Value(n * 4 + 1, Count) ^ Value(n * 4 + 2, Count) ^
                      Value(n * 4 + 3, Count) ^ Value(n * 4 + 4, Count));
    T.Expect(Expected);
}

/* The counts give the hull shader the GPU registers that the name has, when Microsoft's
 * d3dcompiler_47.dll compiles it. The GPU allocates registers in blocks of four. */
static void Hull128(Test &T) { HullWaves(T, "Many", Many, 70); }
static void Hull192(Test &T) { HullWaves(T, "Many", Many, 135); }
static void Hull224(Test &T) { HullWaves(T, "Many", Many, 168); }
static void Hull240(Test &T) { HullWaves(T, "Many", Many, 184); }
static void Hull252(Test &T) { HullWaves(T, "Many", Many, 195); }
static void HullWide(Test &T) { HullWaves(T, "Many", Many, 200); }
static void HullArray(Test &T) { HullWaves(T, "Array", Array, 300); }
static void HullScratch(Test &T) { HullWaves(T, "Many", Many, 800); }

const Case TessellationCases[] =
{
    {"tess_quad", TESS, QuadDomain, "quad patches, a different factor for every edge"},
    {"tess_tri", TESS, TriDomain, "same, triangle patches"},
    {"tess_isoline", TESS, IsolineDomain, "lines, density and detail"},
    {"tess_integer", TESS, PartInteger, "integer: points of an edge, no gaps in patches"},
    {"tess_pow2", TESS, PartPow2, "same, pow2"},
    {"tess_fractional_even", TESS, PartEven, "same, fractional_even"},
    {"tess_fractional_odd", TESS, PartOdd, "same, fractional_odd"},
    {"tess_culled_patches", TESS, CulledPatches, "zero, negative and NaN factors remove a patch"},
    {"tess_winding_quad", TESS, WindingQuad, "triangle_cw and triangle_ccw with every cull mode"},
    {"tess_winding_tri", TESS, WindingTri, "same, triangle patches"},
    {"tess_wireframe", TESS, Wireframe, "wireframe fill mode"},
    {"tess_depth_bias", TESS, DepthBias, "depth test and depth bias"},
    {"tess_points_1", TESS, Points1, "1 control point"},
    {"tess_points_3", TESS, Points3, "3 control points"},
    {"tess_points_4", TESS, Points4, "4 control points"},
    {"tess_points_32", TESS, Points32, "32 control points"},
    {"tess_points_3_to_12", TESS, Points3To12, "3 control points in, 12 out"},
    {"tess_points_32_to_1", TESS, Points32To1, "32 control points in, 1 out"},
    {"tess_many_patches", TESS, ManyPatches, "4096 patches in one draw"},
    {"tess_factor_64", TESS, MaximumFactors, "all factors 64"},
    {"tess_incomplete_patch", TESS, IncompletePatch, "missing vertices drop the last patch"},
    {"tess_ps_primitive_id", TESS, PrimitiveIdInPs, "SV_PrimitiveID in the pixel shader"},
    {"tess_vertex_buffers", TESS, VertexBuffers, "control points from three vertex buffers"},
    {"tess_alternating", TESS, Alternating, "tessellated and plain draws take turns"},
    {"tess_rejected_draw", TESS, RejectedDraw, "a draw the driver drops does not hurt the next one"},
    {"tess_indexed_16", TESS, Indexed16, "16-bit indices, first index, base vertex, vertex reuse"},
    {"tess_indexed_32", TESS, Indexed32, "same, 32-bit indices around 65536"},
    {"tess_instanced", TESS, Instanced, "instance data with two step rates, SV_InstanceID, SV_VertexID"},
    {"tess_indexed_instanced", TESS, IndexedInstanced, "same with 16-bit indices"},
    {"tess_instanced_incomplete", TESS, InstancedIncomplete, "every instance drops its incomplete last patch"},
    {"tess_instanced_primitive_id", TESS, InstancedPrimitiveId, "SV_PrimitiveID of HS and PS restarts per instance"},
    {"tess_instanced_small", TESS, OnePatchInstances, "384 instances of one patch, with SV_PrimitiveID"},
    {"tess_instanced_small_no_id", TESS, OnePatchInstancesNoId, "same, without SV_PrimitiveID"},
    {"tess_instanced_many", TESS, InstancedMany, "5 instances of 1024 patches"},
    {"tess_indirect", TESS, Indirect, "DrawInstancedIndirect"},
    {"tess_indexed_indirect", TESS, IndexedIndirect, "DrawIndexedInstancedIndirect, 32-bit indices"},
    {"tess_indirect_incomplete", TESS, IndirectIncomplete, "the hardware drops the incomplete patches"},
    {"tess_indexed_indirect_many", TESS, IndexedIndirectMany, "5 instances of 1024 patches from the argument buffer"},
    {"tess_mixed_draws", TESS, MixedDraws, "all kinds take turns with plain indexed strips"},
    {"tess_hs_resources", TESS, HsResources, "constant buffers, views and samplers in the hull shader"},
    {"tess_hs_constant_resources", TESS, HsConstantResources, "same, in its patch constant function"},
    {"tess_ds_resources", TESS, DsResources, "same, in the domain shader"},
    {"tess_hs_volume_mips", TESS, HsVolumes, "Texture3D.Load from varying mips in the hull shader"},
    {"tess_hs_constant_volume_mips", TESS, HsConstantVolumes, "same, in its patch constant function"},
    {"tess_ds_volume_mips", TESS, DsVolumes, "same, in the domain shader"},
    {"tess_stage_volume_mips", TESS, StageVolumes, "same two volumes in VS, HS, DS and PS"},
    {"tess_displacement", TESS, Displacement, "factors from constants, points moved by a texture, new objects per draw"},
    {"tess_stage_resources", TESS | GATE_SRV_EXT, StageResources, "same registers, different objects in VS, HS, DS and PS"},
    {"tess_hs_all_slots", TESS | GATE_SRV_EXT, HsAllSlots, "hull shader reads all 128 slots, some unbound"},
    {"tess_hs_constant_all_slots", TESS | GATE_SRV_EXT, HsConstantAllSlots, "same, in its patch constant function"},
    {"tess_ds_all_slots", TESS | GATE_SRV_EXT, DsAllSlots, "same, in the domain shader"},
    {"tess_stage_all_slots", TESS | GATE_SRV_EXT, StageAllSlots, "384 textures, 128 each for HS, DS and PS"},
    {"tess_mrt", TESS, MultipleTargets, "eight color targets, then one"},
    {"tess_msaa", TESS, Multisampled, "four samples per pixel, resolved"},
    {"tess_predicate", TESS | GATE_PREDICATE, Predicated, "occlusion predicate of patches decides about patches"},
    {"tess_ps_uav", TESS | GATE_PS_UAV, PixelUavs, "pixel shader counts and names pixels in two buffers"},
    {"tess_draw_auto", TESS | SO | GATE_DRAW_AUTO, DrawAuto, "DrawAuto of control points from stream output, incomplete patch"},
    {"tess_draw_auto_offset", TESS | SO | GATE_DRAW_AUTO, DrawAutoOffset, "same with a vertex buffer offset"},
    {"tess_gs_quad", TESS_GS, GsQuad, "a geometry shader passes the triangles of quad patches on"},
    {"tess_gs_tri", TESS_GS, GsTri, "same, triangle patches"},
    {"tess_gs_lines", TESS_GS, GsLines, "same, lines of isoline patches"},
    {"tess_gs_points", TESS_GS, GsPoints, "a geometry shader makes a square of every domain point"},
    {"tess_gs_primitive_id", TESS_GS, GsPrimitiveId, "only the geometry shader reads SV_PrimitiveID"},
    {"tess_gs_many_patches", TESS_GS, GsManyPatches, "same, 4096 patches"},
    {"tess_gs_instances", TESS_GS, GsInstances, "three geometry shader instances per triangle"},
    {"tess_gs_resources", TESS_GS, GsResources, "same registers, different objects in HS, DS and GS"},
    {"tess_gs_indexed_instanced", TESS_GS, GsIndexedInstanced, "indexed instanced draw with a geometry shader"},
    {"tess_gs_indexed_indirect", TESS_GS, GsIndexedIndirect, "same, arguments from a buffer"},
    {"tess_gs_instanced_small", TESS_GS, GsSmallInstances, "same, 384 instances of one patch"},
    {"tess_gs_mrt", TESS_GS, GsMultipleTargets, "eight color targets behind a geometry shader, then one"},
    {"tess_so_points", TESS_SO, SoDsPoints, "the domain shader writes its points to a buffer, append, no rasterization"},
    {"tess_so_triangles", TESS_SO, SoDsTriangles, "same, triangles"},
    {"tess_so_raster", TESS_SO, SoDsRaster, "same, also rasterized"},
    {"tess_so_four_buffers", TESS_SO, SoDsFour, "same, four buffers with their own offsets"},
    {"tess_so_instanced", TESS_SO, SoDsInstanced, "same, 3 instances"},
    {"tess_so_indirect", TESS_SO, SoDsIndirect, "same, arguments from a buffer"},
    {"tess_so_constants", TESS_SO, SoDsConstants, "same, with a constant buffer in the domain shader"},
    {"tess_so_gs", TESS_SO, SoGsTriangles, "a geometry shader behind the patches writes, with SV_PrimitiveID"},
    {"tess_so_gs_raster", TESS_SO, SoGsRaster, "same, also rasterized"},
    {"tess_so_gs_four_buffers", TESS_SO, SoGsFour, "same, four buffers with their own offsets"},
    {"tess_so_gs_instanced", TESS_SO, SoGsInstanced, "same, 3 instances"},
    {"tess_so_gs_constants", TESS_SO, SoGsConstants, "same, with constant buffers in domain and geometry shader"},
    {"tess_so_statistics", TESS_SO | GATE_SO_STATS, SoDsStatistics, "SO_STATISTICS and overflow predicate, all triangles fit"},
    {"tess_so_statistics_overflow", TESS_SO | GATE_SO_STATS, SoDsOverflow, "same, the last three do not"},
    {"tess_so_gs_statistics", TESS_SO | GATE_SO_STATS, SoGsStatistics, "same with a geometry shader, all fit"},
    {"tess_so_gs_statistics_overflow", TESS_SO | GATE_SO_STATS, SoGsOverflow, "same with a geometry shader, not all fit"},
    {"tess_gs_alternating", TESS_SO, GsAlternating, "patches and triangles, with and without GS and stream output, take turns"},
    {"tess_scratch", TESS | GATE_SCRATCH, Scratch, "200 registers in VS, HS or DS, then in all of them"},
    {"tess_scratch_vs", TESS | GATE_SCRATCH, ScratchVs, "only the draw with 200 registers in the VS"},
    {"tess_scratch_hs", TESS | GATE_SCRATCH, ScratchHs, "same, HS"},
    {"tess_scratch_ds", TESS | GATE_SCRATCH, ScratchDs, "same, DS"},
    {"tess_hs_128", TESS | GATE_SCRATCH, Hull128, "64 draws, HS with 128 GPU registers, no scratch buffer"},
    {"tess_hs_192", TESS | GATE_SCRATCH, Hull192, "same, 192 GPU registers"},
    {"tess_hs_224", TESS | GATE_SCRATCH, Hull224, "same, 224 GPU registers"},
    {"tess_hs_240", TESS | GATE_SCRATCH, Hull240, "same, 240 GPU registers"},
    {"tess_hs_252", TESS | GATE_SCRATCH, Hull252, "same, 252 GPU registers"},
    {"tess_hs_wide", TESS | GATE_SCRATCH, HullWide, "64 draws, HS with all 256 GPU registers, no scratch buffer"},
    {"tess_hs_array", TESS | GATE_SCRATCH, HullArray, "same, 64 GPU registers and an array in the scratch buffer"},
    {"tess_hs_wide_scratch", TESS | GATE_SCRATCH, HullScratch, "same, 256 GPU registers and the scratch buffer"},
};
const UINT TessellationCaseCount = ARRAYSIZE(TessellationCases);
