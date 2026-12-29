/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Hull shaders, tessellator, domain shaders and their rasterization
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The driver supports no constant buffers, resources or samplers in the HS and DS yet,
 * only one color target and only Draw(). So the factors come from the vertices, and
 * the domain shaders compute the position of each patch from its number.
 *
 * No expected pixel depends on rounding: filled shapes end at pixel edges, points are
 * snapped to pixel centers, and lines pass 0.2 pixels beside the centers.
 */
#include "test.h"

enum { TESS = GATE_TESS | GATE_FL11 };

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
    "PC Constants(InputPatch<VO, IN> v, uint prim : SV_PrimitiveID) {\n"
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

/* Bind numbered vertices for the vertex shader in Code. */
static void Vertices(Test &T, ID3DBlob *Code, UINT Count, UINT In, FACTORS Factors)
{
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"FACTOR", 0, DXGI_FORMAT_R32_FLOAT, 0, 4, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const UINT Stride = sizeof(Vertex), Offset = 0;
    Vertex *Data = (Vertex *)T.Memory(Count * sizeof(Vertex));

    for (UINT i = 0; i < Count; ++i)
    {
        Data[i].Id = i;
        Data[i].Factor = Factors(i / In, i % In);
    }
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data, Count * sizeof(Vertex));
    T.Layout(Elements, ARRAYSIZE(Elements), Code);
    if (!T.Bad())
        T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Offset);
}

/* Bind the hull shader of the shape and the domain shader in Source. */
static void HullAndDomain(Test &T, const Shape &S, const char *Source)
{
    static const char *const Names[] = {"\"isoline\"", "\"tri\"", "\"quad\""};
    char Text[8][16];
    D3D_SHADER_MACRO Macros[] =
    {
        {"DOMAIN", Text[0]}, {"IN", Text[1]}, {"OUT", Text[2]}, {"COLUMNS", Text[3]}, {"CELL", Text[4]},
        {"SIZE", Text[5]}, {"DOMAIN_NAME", Names[S.Domain - 2]}, {"PARTITIONING", S.Partitioning},
        {"OUTPUT", S.Output}, {"PLAIN", S.Plain ? S.Plain : ""}, {NULL, NULL}
    };

    sprintf(Text[0], "%u", S.Domain);
    sprintf(Text[1], "%u", S.In);
    sprintf(Text[2], "%u", S.Out);
    sprintf(Text[3], "%u", S.Columns);
    sprintf(Text[4], "%u", S.Cell);
    sprintf(Text[5], "%u.%u", (UINT)S.Size, (UINT)(S.Size * 10) % 10);
    T.Hs(TessHs, Macros);
    T.Ds(Source, Macros);
    T.Topology(PatchList(S.In));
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

static void IsolineDomain(Test &T)
{
    static const Shape S = {2, 2, 2, "\"integer\"", "\"line\"", 4, 32, 24.0f};

    T.Targets(128, 64);
    Pipeline(T, S, LineDs, 8 * S.In, LineFactors);
    T.Draw(8 * S.In);
    Pixels Expected = T.Image();
    for (UINT n = 0; n < 8; ++n)
        for (UINT k = 0; k < (UINT)LineFactors(n, 0); ++k)
            Expected.Rect(n % 4 * 32, n / 4 * 32 + k * 2, 24, 1, PIXEL(n + 1, k + 1, n * 2 + 1, 255));
    T.Expect(Expected);
}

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
};
const UINT TessellationCaseCount = ARRAYSIZE(TessellationCases);
