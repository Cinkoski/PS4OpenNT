/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Geometry shader input order, emission, resources and outputs
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "test.h"
#include "primitives.h"
#include "passed_ids_shaders.h"

/* ID = 1, 2, 3, ... for Count vertices, so no valid ID equals zero. */
static ID3DBlob *NumberedVertices(Test &T, UINT Count)
{
    UINT *Values = (UINT *)T.Memory(Count * sizeof(UINT));
    ID3DBlob *Code = T.Compile("vs_4_0", VsId);

    for (UINT i = 0; i < Count; ++i)
        Values[i] = i + 1;
    T.Vs(Code);
    T.Ids(Code, Values, Count);
    return Code;
}

/* ---------------------------------------------------- input primitives -- */

/* One pixel column per primitive: row 0 and 1 hold the IDs in input order. */
static const char OrderGs[] =
    "struct VO { uint id : ID; };\n"
    "[maxvertexcount(2)]\n"
    "void main(PRIMITIVE VO v[COUNT], uint prim : SV_PrimitiveID, inout PointStream<GO> s) {\n"
    "  GO o; uint a = v[0].id, b = 0, c = 0, d = 0, e = 0, f = 0;\n"
    "#if COUNT > 1\n  b = v[1].id;\n#endif\n"
    "#if COUNT > 2\n  c = v[2].id;\n#endif\n"
    "#if COUNT > 3\n  d = v[3].id;\n#endif\n"
    "#if COUNT > 4\n  e = v[4].id; f = v[5].id;\n#endif\n"
    "  o.p = Center(prim, 0); o.c = Color(a, b, c, prim + 1); s.Append(o);\n"
    "  o.p = Center(prim, 1); o.c = Color(d, e, f, 200); s.Append(o);\n"
    "}\n";

static void Order(Test &T, D3D11_PRIMITIVE_TOPOLOGY Topology, const char *Primitive, UINT Vertices)
{
    const UINT Size = PrimitiveSize(Topology), Count = PrimitiveCount(Topology, Vertices);
    char SizeText[4];
    D3D_SHADER_MACRO Macros[] = {{"PRIMITIVE", Primitive}, {"COUNT", SizeText}, {NULL, NULL}};

    sprintf(SizeText, "%u", Size);
    T.Targets(32, 32);
    NumberedVertices(T, Vertices);
    T.Gs(OrderGs, Macros);
    T.Ps(PsColor);
    T.Topology(Topology);
    T.Draw(Vertices);

    Pixels Expected = T.Image();
    for (UINT i = 0; i < Count; ++i)
    {
        UINT v[6] = {};
        PrimitiveVertices(Topology, i, Count, v);
        for (UINT j = 0; j < Size; ++j)
            ++v[j];
        Expected.At(i, 0) = PIXEL(v[0], v[1], v[2], i + 1);
        Expected.At(i, 1) = PIXEL(v[3], v[4], v[5], 200);
    }
    T.Expect(Expected);
}

static void PointList(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, "point", 9); }
/* The odd counts leave an incomplete primitive at the end, which is dropped. */
static void LineList(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_LINELIST, "line", 13); }
static void LineStrip(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, "line", 9); }
static void TriangleList(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, "triangle", 16); }
static void TriangleStrip(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, "triangle", 9); }
static void LineListAdj(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_LINELIST_ADJ, "lineadj", 22); }
static void LineStripAdj(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ, "lineadj", 10); }
static void TriangleListAdj(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ, "triangleadj", 27); }
static void TriangleStripAdj1(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ, "triangleadj", 6); }
static void TriangleStripAdj(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ, "triangleadj", 14); }
static void TriangleStripAdjEven(Test &T) { Order(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ, "triangleadj", 16); }

/* ---------------------------------------------------- output topologies -- */

static void OutputTriangles(Test &T)
{
    /* Column 0: clockwise strip, visible. Column 1: counterclockwise, culled.
     * The strips flip the winding of every second triangle back. */
    T.Targets(32, 32);
    NumberedVertices(T, 4);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(8)]\n"
         "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
         "  GO o; float y = (v[0].id - 1) * 8; o.c = Color(v[0].id, 20, 30, 40);\n"
         "  o.p = Corner(2, y); s.Append(o); o.p = Corner(8, y); s.Append(o);\n"
         "  o.p = Corner(2, y + 6); s.Append(o); o.p = Corner(8, y + 6); s.Append(o);\n"
         "  s.RestartStrip();\n"
         "  o.p = Corner(18, y); s.Append(o); o.p = Corner(18, y + 6); s.Append(o);\n"
         "  o.p = Corner(24, y); s.Append(o); o.p = Corner(24, y + 6); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(4);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 4; ++i)
        Expected.Rect(2, i * 8, 6, 6, PIXEL(i + 1, 20, 30, 40));
    T.Expect(Expected);
}

static void OutputLines(Test &T)
{
    /* The last pixel of a line is not drawn (diamond-exit rule). */
    T.Targets(32, 32);
    NumberedVertices(T, 4);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(5)]\n"
         "void main(point VO v[1], inout LineStream<GO> s) {\n"
         "  GO o; float y = v[0].id * 4; o.c = Color(v[0].id, 50, 60, 70);\n"
         "  o.p = Center(2, y); s.Append(o); o.p = Center(6, y); s.Append(o); o.p = Center(11, y); s.Append(o);\n"
         "  s.RestartStrip();\n"
         "  o.p = Center(20, y); s.Append(o); o.p = Center(27, y); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(4);
    Pixels Expected = T.Image();
    for (UINT i = 1; i <= 4; ++i)
    {
        Expected.Rect(2, i * 4, 9, 1, PIXEL(i, 50, 60, 70));
        Expected.Rect(20, i * 4, 7, 1, PIXEL(i, 50, 60, 70));
    }
    T.Expect(Expected);
}

/* Real triangles through the whole pipeline, front faces only. */
static void Passthrough(Test &T, D3D11_PRIMITIVE_TOPOLOGY Topology)
{
    static const D3D11_INPUT_ELEMENT_DESC Element =
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    static const float Strip[][2] = {{4, 4}, {12, 4}, {4, 12}, {12, 12}, {4, 20}, {12, 20}, {4, 28}, {12, 28}};
    static const float List[][2] = {{4, 4}, {12, 4}, {4, 28}, {12, 4}, {12, 28}, {4, 28}};
    const bool IsStrip = Topology == D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    const UINT Stride = sizeof(Strip[0]), Offset = 0;

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", "float4 main(float2 p : POSITION) : SV_Position { return Corner(p.x, p.y); }\n");
    T.Vs(Code);
    T.Layout(&Element, 1, Code);
    ID3D11Buffer *Vertices = T.Buffer(D3D11_BIND_VERTEX_BUFFER, IsStrip ? Strip : List,
                                      IsStrip ? sizeof(Strip) : sizeof(List));
    /* A bare array input would hit a vkd3d bug: one register per element. */
    T.Gs("struct VP { float4 p : SV_Position; };\n"
         "[maxvertexcount(6)]\n"
         "void main(triangle VP v[3], inout TriangleStream<GO> s) {\n"
         "  GO o; uint i;\n"
         "  o.c = Color(100, 110, 120, 130);\n"
         "  for (i = 0; i < 3; ++i) { o.p = v[i].p; s.Append(o); }\n"
         "  s.RestartStrip();\n"
         "  for (i = 0; i < 3; ++i) { o.p = v[2 - i].p + float4(1, 0, 0, 0); s.Append(o); }\n"
         "}\n");
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
    T.Topology(Topology);
    T.Draw(IsStrip ? ARRAYSIZE(Strip) : ARRAYSIZE(List));
    Pixels Expected = T.Image();
    Expected.Rect(4, 4, 8, 24, PIXEL(100, 110, 120, 130));
    T.Expect(Expected);
}

static void WindingList(Test &T) { Passthrough(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); }
static void WindingStrip(Test &T) { Passthrough(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP); }

/* ------------------------------------------------------------- emission -- */

static void EmitBranch(Test &T)
{
    /* ID n emits n % 6 points, an extra one only if n is odd, and none for 6. */
    T.Targets(32, 32);
    NumberedVertices(T, 16);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(7)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o; uint id = v[0].id; uint k;\n"
         "  for (k = 0; k < id % 6; ++k) {\n"
         "    o.p = Center(k, id); o.c = Color(id, k, 1, 255); s.Append(o);\n"
         "  }\n"
         "  if (id & 1) { o.p = Center(20, id); o.c = Color(id, 9, 2, 255); s.Append(o); }\n"
         "}\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(16);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= 16; ++id)
    {
        for (UINT k = 0; k < id % 6; ++k)
            Expected.At(k, id) = PIXEL(id, k, 1, 255);
        if (id & 1)
            Expected.At(20, id) = PIXEL(id, 9, 2, 255);
    }
    T.Expect(Expected);
}

static void EmitCut(Test &T)
{
    /* Nested loops with a cut in a branch: strips of different lengths. ID n
     * draws quads of 2x2 pixels, except where the column equals n. */
    T.Targets(32, 32);
    NumberedVertices(T, 7);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(32)]\n"
         "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
         "  GO o; uint id = v[0].id;\n"
         "  o.c = Color(id, 80, 90, 255);\n"
         "  for (uint q = 0; q < 8; ++q) {\n"
         "    if (q == id) continue;\n"
         "    for (uint k = 0; k < 4; ++k) {\n"
         "      o.p = Corner(q * 4 + (k & 1) * 2, id * 4 + (k >> 1) * 2); s.Append(o);\n"
         "    }\n"
         "    if (q != 7) s.RestartStrip();\n"
         "  }\n"
         "}\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(7);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= 7; ++id)
        for (UINT q = 0; q < 8; ++q)
            if (q != id)
                Expected.Rect(q * 4, id * 4, 2, 2, PIXEL(id, 80, 90, 255));
    T.Expect(Expected);
}

static void ManyVertices(Test &T, UINT Vertices, UINT Primitives)
{
    char Count[8];
    D3D_SHADER_MACRO Macros[] = {{"VERTICES", Count}, {NULL, NULL}};

    sprintf(Count, "%u", Vertices);
    T.Targets(128, 32);
    NumberedVertices(T, Primitives);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(VERTICES)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o;\n"
         "  for (uint k = 0; k < VERTICES; ++k) {\n"
         "    o.p = Center(k, v[0].id); o.c = Color(k, v[0].id, 255 - k, 255); s.Append(o);\n"
         "  }\n"
         "}\n", Macros);
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(Primitives);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= Primitives; ++id)
        for (UINT k = 0; k < Vertices; ++k)
            Expected.At(k, id) = PIXEL(k, id, 255 - k, 255);
    T.Expect(Expected);
}

static void Emit17(Test &T) { ManyVertices(T, 17, 20); }
static void Emit64(Test &T) { ManyVertices(T, 64, 20); }
/* 128 vertices of 8 scalars reach the limit of 1024. */
static void Emit128(Test &T) { ManyVertices(T, 128, 30); }

/* ------------------------------------------------------------ resources -- */

static void ConstantBuffers(Test &T)
{
    UINT Words[16 * 4], Other[16 * 4];

    for (UINT i = 0; i < ARRAYSIZE(Words); ++i)
    {
        Words[i] = 10 + i;
        Other[i] = 200;
    }
    T.Targets(32, 32);
    NumberedVertices(T, 16);
    T.Gs("struct VO { uint id : ID; };\n"
         "cbuffer A : register(b0) { uint4 a[16]; };\n"
         "cbuffer B : register(b13) { uint4 b[16]; };\n"
         "[maxvertexcount(2)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o; uint i = v[0].id - 1;\n"
         "  o.p = Center(i, 0); o.c = a[i] / 255.0; s.Append(o);\n"
         "  o.p = Center(i, 1); o.c = b[15 - i].wzyx / 255.0; s.Append(o);\n"
         "}\n");
    T.Ps("cbuffer A : register(b0) { uint4 a[16]; };\n"
         "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return a[3].x == 200 ? c : 0; }\n");
    ID3D11Buffer *A = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Words, sizeof(Words));
    ID3D11Buffer *B = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Words, sizeof(Words));
    ID3D11Buffer *P = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Other, sizeof(Other));
    if (T.Bad())
        return;
    T.Ctx->GSSetConstantBuffers(0, 1, &A);
    T.Ctx->GSSetConstantBuffers(13, 1, &B);
    T.Ctx->PSSetConstantBuffers(0, 1, &P);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(16);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 16; ++i)
    {
        const UINT *Row = Words + (15 - i) * 4;
        Expected.At(i, 0) = PIXEL(Words[i * 4], Words[i * 4 + 1], Words[i * 4 + 2], Words[i * 4 + 3]);
        Expected.At(i, 1) = PIXEL(Row[3], Row[2], Row[1], Row[0]);
    }
    T.Expect(Expected);
}

static void Textures(Test &T)
{
    UINT Texels[8 * 4], Elements[16 * 4];

    for (UINT i = 0; i < ARRAYSIZE(Texels); ++i)
        Texels[i] = PIXEL(i * 2, 100 + i, 200 - i, 255);
    for (UINT i = 0; i < ARRAYSIZE(Elements); ++i)
        Elements[i] = 150 + i;
    T.Targets(32, 32);
    NumberedVertices(T, 32);
    T.Gs("struct VO { uint id : ID; };\n"
         "Texture2D t : register(t2); Buffer<uint4> b : register(t5);\n"
         "SamplerState nearest : register(s1); SamplerState blend : register(s4);\n"
         "[maxvertexcount(5)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o; uint i = v[0].id - 1; uint x = i % 8, y = i / 8; uint w, h, m;\n"
         "  o.p = Center(i, 0); o.c = t.Load(int3(x, y, 0)); s.Append(o);\n"
         "  o.p = Center(i, 1); o.c = t.SampleLevel(nearest, float2((x + 0.5) / 8, (y + 0.5) / 4), 0); s.Append(o);\n"
         /* Halfway between two texels: red grows by 2 per texel in x. */
         "  if (x < 7) { o.p = Center(i, 2);\n"
         "    o.c = t.SampleLevel(blend, float2((x + 1.0) / 8, (y + 0.5) / 4), 0).rrrr; s.Append(o); }\n"
         "  o.p = Center(i, 3); o.c = b.Load(i % 16) / 255.0; s.Append(o);\n"
         "  t.GetDimensions(0, w, h, m); o.p = Center(i, 4); o.c = Color(w, h, m, 255); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    ID3D11ShaderResourceView *Texture = T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, 4, 1,
            D3D11_BIND_SHADER_RESOURCE, Texels, 8 * sizeof(UINT)));
    ID3D11ShaderResourceView *Buffer = T.BufferSrv(Elements, sizeof(Elements), DXGI_FORMAT_R32G32B32A32_UINT, 16);
    ID3D11SamplerState *Nearest = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    ID3D11SamplerState *Blend = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR);
    if (T.Bad())
        return;
    T.Ctx->GSSetShaderResources(2, 1, &Texture);
    T.Ctx->GSSetShaderResources(5, 1, &Buffer);
    T.Ctx->GSSetSamplers(1, 1, &Nearest);
    T.Ctx->GSSetSamplers(4, 1, &Blend);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(32);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 32; ++i)
    {
        const UINT *Row = Elements + (i % 16) * 4;
        Expected.At(i, 0) = Expected.At(i, 1) = Texels[i];
        if (i % 8 < 7)
            Expected.At(i, 2) = (i * 2 + 1) * 0x01010101U;
        Expected.At(i, 3) = PIXEL(Row[0], Row[1], Row[2], Row[3]);
        Expected.At(i, 4) = PIXEL(8, 4, 1, 255);
    }
    T.Expect(Expected);
}

/* ------------------------------------------------------- targets, draws -- */

static void MultipleTargets(Test &T)
{
    T.Targets(32, 32, 8);
    NumberedVertices(T, 8);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
         "  GO o; float x = v[0].id * 3; o.c = Color(v[0].id, 20, 30, 40);\n"
         "  o.p = Corner(x, 5); s.Append(o); o.p = Corner(x + 2, 5); s.Append(o);\n"
         "  o.p = Corner(x, 25); s.Append(o); o.p = Corner(x + 2, 25); s.Append(o);\n"
         "}\n");
    T.Ps("struct PO { float4 c[8] : SV_Target; };\n"
         "PO main(float4 p : SV_Position, float4 c : COLOR) {\n"
         "  PO o; [unroll] for (uint i = 0; i < 8; ++i) o.c[i] = c + float4(0, i, 0, 0) / 255.0; return o;\n"
         "}\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(8);
    for (UINT i = 0; i < 8 && !T.Bad(); ++i)
    {
        Pixels Expected = T.Image();
        for (UINT id = 1; id <= 8; ++id)
            Expected.Rect(id * 3, 5, 2, 20, PIXEL(id, 20 + i, 30, 40));
        T.Expect(Expected, i);
    }
}

static void Indexed(Test &T)
{
    static const USHORT Indices[] = {99, 99, 3, 1, 0, 4, 2, 5, 5, 3, 4};
    char Size[] = "3";
    D3D_SHADER_MACRO Macros[] = {{"PRIMITIVE", "triangle"}, {"COUNT", Size}, {NULL, NULL}};

    T.Targets(32, 32);
    NumberedVertices(T, 16);
    T.Gs(OrderGs, Macros);
    T.Ps(PsColor);
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));
    if (T.Bad())
        return;
    T.Ctx->IASetIndexBuffer(Buffer, DXGI_FORMAT_R16_UINT, 0);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Ctx->DrawIndexed(9, 2, 7);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 3; ++i)
    {
        const USHORT *v = Indices + 2 + i * 3;
        Expected.At(i, 0) = PIXEL(v[0] + 8, v[1] + 8, v[2] + 8, i + 1);
        Expected.At(i, 1) = PIXEL(0, 0, 0, 200);
    }
    T.Expect(Expected);
}

static void IndexedCut(Test &T)
{
    /* A cut starts a strip with even winding; the primitive ID runs on. */
    static const UINT Indices[] = {0, 1, 2, 3, 0xffffffffU, 4, 5, 6, 7, 8};
    static const UINT Order[][3] = {{0, 1, 2}, {1, 3, 2}, {4, 5, 6}, {5, 7, 6}, {6, 7, 8}};
    char Size[] = "3";
    D3D_SHADER_MACRO Macros[] = {{"PRIMITIVE", "triangle"}, {"COUNT", Size}, {NULL, NULL}};

    T.Targets(32, 32);
    NumberedVertices(T, 16);
    T.Gs(OrderGs, Macros);
    T.Ps(PsColor);
    ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));
    if (T.Bad())
        return;
    T.Ctx->IASetIndexBuffer(Buffer, DXGI_FORMAT_R32_UINT, 0);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    T.Ctx->DrawIndexed(ARRAYSIZE(Indices), 0, 0);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(Order); ++i)
    {
        Expected.At(i, 0) = PIXEL(Order[i][0] + 1, Order[i][1] + 1, Order[i][2] + 1, i + 1);
        Expected.At(i, 1) = PIXEL(0, 0, 0, 200);
    }
    T.Expect(Expected);
}

static void Instanced(Test &T, bool UseIndices)
{
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"INST", 0, DXGI_FORMAT_R32_UINT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    static const UINT Vertices[] = {11, 12, 13, 14, 15, 16, 17, 18}, Instances[] = {90, 91, 92, 93, 94, 95};
    static const UINT Strides[] = {4, 4}, Offsets[] = {0, 0};
    static const UINT Indices[] = {7, 6, 5, 4, 3, 2};

    /* Three lines per instance, instances 2..4 of the instance data. */
    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0",
        "struct VO { uint id : ID; uint data : DATA; uint inst : INST; };\n"
        "VO main(uint id : ID, uint data : INST, uint inst : SV_InstanceID) {\n"
        "  VO o; o.id = id; o.data = data; o.inst = inst; return o; }\n");
    T.Vs(Code);
    T.Layout(Elements, 2, Code);
    T.Gs("struct VO { uint id : ID; uint data : DATA; uint inst : INST; };\n"
         "[maxvertexcount(1)]\n"
         "void main(line VO v[2], uint prim : SV_PrimitiveID, inout PointStream<GO> s) {\n"
         "  GO o; o.p = Center(prim, v[1].inst);\n"
         "  o.c = Color(v[0].id, v[1].id, v[0].data, 100 + prim); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    ID3D11Buffer *Buffers[] = {T.Buffer(D3D11_BIND_VERTEX_BUFFER, Vertices, sizeof(Vertices)),
                               T.Buffer(D3D11_BIND_VERTEX_BUFFER, Instances, sizeof(Instances))};
    ID3D11Buffer *Index = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 2, Buffers, Strides, Offsets);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    if (UseIndices)
    {
        T.Ctx->IASetIndexBuffer(Index, DXGI_FORMAT_R32_UINT, 0);
        T.Ctx->DrawIndexedInstanced(6, 3, 0, 0, 2);
    }
    else
        T.Ctx->DrawInstanced(6, 3, 1, 2);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 3; ++i)
        for (UINT p = 0; p < 3; ++p)
        {
            UINT a = UseIndices ? Vertices[Indices[p * 2]] : Vertices[1 + p * 2];
            UINT b = UseIndices ? Vertices[Indices[p * 2 + 1]] : Vertices[2 + p * 2];
            Expected.At(p, i) = PIXEL(a, b, Instances[2 + i], 100 + p);
        }
    T.Expect(Expected);
}

static void DrawInstanced(Test &T) { Instanced(T, false); }
static void DrawIndexedInstanced(Test &T) { Instanced(T, true); }

/* The vertex shader passes its SV_VertexID and SV_InstanceID on under these names. */
static void PassedIds(Test &T)
{
    ID3D11VertexShader *Vs = NULL;
    ID3D11GeometryShader *Gs = NULL;

    T.Targets(32, 32);
    T.Ps(PsColor);
    if (T.Bad() || !T.Check(T.Dev->CreateVertexShader(PassIdsVs, sizeof(PassIdsVs), NULL, &Vs), "CreateVertexShader"))
        return;
    T.Own(Vs);
    if (!T.Check(T.Dev->CreateGeometryShader(PassIdsGs, sizeof(PassIdsGs), NULL, &Gs), "CreateGeometryShader"))
        return;
    T.Own(Gs);
    T.Ctx->VSSetShader(Vs, NULL, 0);
    T.Ctx->GSSetShader(Gs, NULL, 0);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    T.Ctx->DrawInstanced(6, 3, 0, 0);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 3; ++i)
        for (UINT p = 0; p < 3; ++p)
            Expected.At(p, i) = PIXEL(50 + p * 2, 51 + p * 2, 10 + i, p + 1);
    T.Expect(Expected);
}

/* The geometry shader reads two components and a register that the vertex shader does not write. */
static void MissingInputs(Test &T)
{
    static const UINT Values[] = {1, 2, 3, 4, 5, 6, 7, 8};

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0",
        "struct VO { uint4 id : ID; float2 part : PART; };\n"
        "VO main(uint id : ID) { VO o; o.id = uint4(id, 20, 30, 40); o.part = float2(id, 50); return o; }\n");
    T.Vs(Code);
    T.Ids(Code, Values, ARRAYSIZE(Values));
    T.Gs("struct VO { uint4 id : ID; float4 part : PART; float4 none : NONE; };\n"
         "[maxvertexcount(3)]\n"
         "void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  GO o; uint i = v[0].id.x;\n"
         "  o.p = Center(i, 0); o.c = v[0].id / 255.0; s.Append(o);\n"
         "  o.p = Center(i, 1); o.c = v[0].part / 255.0 + float4(0, 0, 60, 70) / 255.0; s.Append(o);\n"
         "  o.p = Center(i, 2); o.c = v[0].none / 255.0 + float4(10, 20, 30, 40) / 255.0; s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(ARRAYSIZE(Values));
    Pixels Expected = T.Image();
    for (UINT i = 1; i <= ARRAYSIZE(Values); ++i)
    {
        Expected.At(i, 0) = PIXEL(i, 20, 30, 40);
        Expected.At(i, 1) = PIXEL(i, 50, 60, 70);
        Expected.At(i, 2) = PIXEL(10, 20, 30, 40);
    }
    T.Expect(Expected);
}

/* -------------------------------------------------------- system values -- */

static void PrimitiveId(Test &T)
{
    /* The pixel shader reads the value the geometry shader wrote. */
    T.Targets(32, 32);
    NumberedVertices(T, 12);
    T.Gs("struct VO { uint id : ID; };\n"
         "struct PO { float4 p : SV_Position; uint prim : SV_PrimitiveID; };\n"
         "[maxvertexcount(4)]\n"
         "void main(line VO v[2], uint prim : SV_PrimitiveID, inout TriangleStream<PO> s) {\n"
         "  PO o; o.prim = 1000 + prim * 3 + v[1].id * 2;\n"
         "  for (uint k = 0; k < 4; ++k) { o.p = Corner(prim * 5 + (k & 1) * 4, (k >> 1) * 20); s.Append(o); }\n"
         "}\n");
    T.Ps("float4 main(float4 p : SV_Position, uint prim : SV_PrimitiveID) : SV_Target {\n"
         "  return Color(prim & 255, prim >> 8, 7, 8); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    T.Draw(12);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 6; ++i)
        Expected.Rect(i * 5, 0, 4, 20, PIXEL((1004 + i * 7) & 255, (1004 + i * 7) >> 8, 7, 8));
    T.Expect(Expected);
}

static void NoInput(Test &T)
{
    /* Reads SV_PrimitiveID only, so the vertices bring no attribute at all. */
    T.Targets(32, 32);
    T.Vs("void main() {}\n");
    T.Gs("struct VO {};\n"
         "[maxvertexcount(1)]\n"
         "void main(point VO v[1], uint prim : SV_PrimitiveID, inout PointStream<GO> s) {\n"
         "  GO o; o.p = Center(prim, prim * 2); o.c = Color(prim, 1, 2, 3); s.Append(o); }\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(10);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 10; ++i)
        Expected.At(i, i * 2) = PIXEL(i, 1, 2, 3);
    T.Expect(Expected);
}

static const char LayerGs[] =
    "#ifndef LAYERS\n#define LAYERS 6\n#endif\n"
    "struct VO { uint id : ID; };\n"
    "struct LO { float4 p : SV_Position; float4 c : COLOR; uint layer : SV_RenderTargetArrayIndex; };\n"
    "[maxvertexcount(24)]\n"
    "void main(point VO v[1], inout TriangleStream<LO> s) {\n"
    "  LO o;\n"
    "  for (uint l = 0; l < LAYERS; ++l) {\n"
    "    o.layer = l; o.c = Color(v[0].id, l * 10, 30, 40);\n"
    "    for (uint k = 0; k < 4; ++k) {\n"
    "      o.p = Corner(v[0].id * 8 + (k & 1) * (l + 1), (k >> 1) * 16); o.p.z = 0.25 + l * 0.125; s.Append(o); }\n"
    "    s.RestartStrip();\n"
    "  }\n"
    "}\n";

static void Layers(Test &T)
{
    T.Targets(32, 32, 1, 6);
    NumberedVertices(T, 2);
    T.Gs(LayerGs);
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(2);
    for (UINT l = 0; l < 6 && !T.Bad(); ++l)
    {
        Pixels Expected = T.Image();
        for (UINT id = 1; id <= 2; ++id)
            Expected.Rect(id * 8, 0, l + 1, 16, PIXEL(id, l * 10, 30, 40));
        T.Expect(Expected, 0, l);
    }
}

static void LayersMrt(Test &T)
{
    T.Targets(32, 32, 2, 6);
    NumberedVertices(T, 2);
    T.Gs(LayerGs);
    T.Ps("struct PO { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
         "PO main(float4 p : SV_Position, float4 c : COLOR) { PO o; o.a = c; o.b = c.wzyx; return o; }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(2);
    for (UINT l = 0; l < 6 && !T.Bad(); ++l)
    {
        Pixels First = T.Image(), Second = T.Image();
        for (UINT id = 1; id <= 2; ++id)
        {
            First.Rect(id * 8, 0, l + 1, 16, PIXEL(id, l * 10, 30, 40));
            Second.Rect(id * 8, 0, l + 1, 16, PIXEL(40, 30, l * 10, id));
        }
        T.Expect(First, 0, l);
        T.Expect(Second, 1, l);
    }
}

static void LayersDepth(Test &T, DXGI_FORMAT Format)
{
    /* Cleared to 0.5, LESS: layers 0 and 1 (0.25, 0.375) pass, 2..5 do not. */
    T.Targets(32, 32, 1, 6);
    ID3D11DepthStencilView *Depth = T.Dsv(T.Texture(Format, 32, 32, 6, D3D11_BIND_DEPTH_STENCIL));
    NumberedVertices(T, 2);
    T.Gs(LayerGs);
    T.Ps(PsColor);
    if (T.Bad())
        return;
    ID3D11RenderTargetView *View = T.TargetView(0);
    T.Ctx->ClearDepthStencilView(Depth, D3D11_CLEAR_DEPTH, 0.5f, 0);
    T.Ctx->OMSetRenderTargets(1, &View, Depth);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(2);
    for (UINT l = 0; l < 6 && !T.Bad(); ++l)
    {
        Pixels Expected = T.Image();
        for (UINT id = 1; id <= 2 && l < 2; ++id)
            Expected.Rect(id * 8, 0, l + 1, 16, PIXEL(id, l * 10, 30, 40));
        T.Expect(Expected, 0, l);
    }
}

static void LayersZ(Test &T) { LayersDepth(T, DXGI_FORMAT_D32_FLOAT); }
static void LayersStencil(Test &T) { LayersDepth(T, DXGI_FORMAT_D24_UNORM_S8_UINT); }

/*
 * A shadow map: one draw without a pixel shader and without targets writes depth and stencil
 * of Count slices from First on. Then a pixel shader reads all slices: row 0 shows depth,
 * row 1 stencil, and row 2 the depth of a cube through directions. One tile for each slice.
 */
static void ShadowMap(Test &T, DXGI_FORMAT Format, DXGI_FORMAT DepthFormat, DXGI_FORMAT DepthRead,
                      DXGI_FORMAT StencilRead, bool Cube, UINT Slices, UINT First, UINT Count)
{
    enum { SIZE = 32 };
    char CountText[4];
    const D3D_SHADER_MACRO Macros[] = {{"LAYERS", CountText}, {NULL, NULL}};
    ID3D11DepthStencilView *All = NULL, *Part = NULL;
    ID3D11DepthStencilState *State = NULL;
    D3D11_DEPTH_STENCIL_VIEW_DESC ViewDesc = {};
    D3D11_DEPTH_STENCIL_DESC StateDesc = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC ReadDesc = {};

    T.Targets(SIZE, SIZE);
    ID3D11Texture2D *Map = T.Mips(Format, SIZE, SIZE, 1, Slices, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE,
                                  Cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0);
    NumberedVertices(T, 2);
    sprintf(CountText, "%u", Count);
    T.Gs(LayerGs, Macros);
    if (T.Bad())
        return;
    ViewDesc.Format = DepthFormat;
    ViewDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    ViewDesc.Texture2DArray.ArraySize = Slices;
    if (!T.Check(T.Dev->CreateDepthStencilView(Map, &ViewDesc, &All), "CreateDepthStencilView (all slices)"))
        return;
    T.Own(All);
    ViewDesc.Texture2DArray.FirstArraySlice = First;
    ViewDesc.Texture2DArray.ArraySize = Count;
    if (!T.Check(T.Dev->CreateDepthStencilView(Map, &ViewDesc, &Part), "CreateDepthStencilView"))
        return;
    T.Own(Part);
    StateDesc.DepthEnable = TRUE;
    StateDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    StateDesc.DepthFunc = D3D11_COMPARISON_LESS;
    StateDesc.StencilEnable = TRUE;
    StateDesc.StencilReadMask = StateDesc.StencilWriteMask = 0xff;
    StateDesc.FrontFace.StencilFailOp = StateDesc.FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
    StateDesc.FrontFace.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
    StateDesc.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    StateDesc.BackFace = StateDesc.FrontFace;
    if (!T.Check(T.Dev->CreateDepthStencilState(&StateDesc, &State), "CreateDepthStencilState"))
        return;
    T.Own(State);
    T.Ctx->ClearDepthStencilView(All, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 9);
    T.Ctx->PSSetShader(NULL, NULL, 0);
    T.Ctx->OMSetRenderTargets(0, NULL, Part);
    T.Ctx->OMSetDepthStencilState(State, 77);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(2);

    T.Ctx->OMSetDepthStencilState(NULL, 0);
    T.Ctx->GSSetShader(NULL, NULL, 0);
    T.Targets(SIZE * Slices, SIZE * 3);
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n");
    T.Ps("Texture2DArray<float> depth : register(t0); Texture2DArray<uint2> stencil : register(t1);\n"
         "TextureCube<float> cube : register(t2); SamplerState nearest : register(s0);\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  uint2 xy = (uint2)p.xy % 32; uint slice = (uint)p.x / 32, row = (uint)p.y / 32;\n"
         "  float u = (xy.x + 0.5) / 16 - 1, v = (xy.y + 0.5) / 16 - 1; float3 d;\n"
         "  if (slice == 0) d = float3(1, -v, -u); else if (slice == 1) d = float3(-1, -v, u);\n"
         "  else if (slice == 2) d = float3(u, 1, v); else if (slice == 3) d = float3(u, -1, -v);\n"
         "  else if (slice == 4) d = float3(u, -v, 1); else d = float3(-u, -v, -1);\n"
         "  float z = depth.Load(int4(xy, slice, 0)); uint s = stencil.Load(int4(xy, slice, 0)).g;\n"
         "  float c = cube.SampleLevel(nearest, d, 0);\n"
         "  return Color(row == 0 ? z * 200 + 0.5 : row == 1 ? s : c * 200 + 0.5, slice, row, 255); }\n");
    ID3D11ShaderResourceView *Views[3] = {};
    ReadDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    ReadDesc.Texture2DArray.MipLevels = 1;
    ReadDesc.Texture2DArray.ArraySize = Slices;
    ReadDesc.Format = DepthRead;
    Views[0] = T.Srv(Map, &ReadDesc);
    ReadDesc.Format = StencilRead;
    Views[1] = T.Srv(Map, &ReadDesc);
    if (Cube)
    {
        memset(&ReadDesc, 0, sizeof(ReadDesc));
        ReadDesc.Format = DepthRead;
        ReadDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        ReadDesc.TextureCube.MipLevels = 1;
        Views[2] = T.Srv(Map, &ReadDesc);
    }
    ID3D11SamplerState *Nearest = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    if (T.Bad())
        return;
    T.Ctx->PSSetShaderResources(0, 3, Views);
    T.Ctx->PSSetSamplers(0, 1, &Nearest);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Draw(3);

    Pixels Expected = T.Image();
    for (UINT s = 0; s < Slices; ++s)
        for (UINT Row = 0; Row < 3; ++Row)
        {
            const bool Empty = Row == 2 && !Cube;       /* the cube view is unbound */

            Expected.Rect(s * SIZE, Row * SIZE, SIZE, SIZE, PIXEL(Empty ? 0 : Row == 1 ? 9 : 200, s, Row, 255));
            if (Empty || s < First || s >= First + Count)
                continue;
            /* LayerGs writes depth 0.25 + layer / 8 to two rectangles that grow with the layer. */
            for (UINT id = 1; id <= 2; ++id)
                Expected.Rect(s * SIZE + id * 8, Row * SIZE, s - First + 1, 16,
                              PIXEL(Row == 1 ? 77 : 50 + (s - First) * 25, s, Row, 255));
        }
    T.Expect(Expected);
}

static void ShadowCube(Test &T)
{
    ShadowMap(T, DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_R24_UNORM_X8_TYPELESS,
              DXGI_FORMAT_X24_TYPELESS_G8_UINT, true, 6, 0, 6);
}

static void ShadowCascades(Test &T)
{
    ShadowMap(T, DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS,
              DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, false, 5, 1, 3);
}

static const char ViewportGs[] =
    "struct VO { uint id : ID; };\n"
    "struct LO { float4 p : SV_Position; float4 c : COLOR; uint vp : SV_ViewportArrayIndex; };\n"
    "[maxvertexcount(4)]\n"
    "void main(point VO v[1], inout TriangleStream<LO> s) {\n"
    "  LO o; uint i = v[0].id - 1; o.vp = i; o.c = Color(i + 1, 2, 3, 4);\n"
    "  o.p = float4(-1, 1, 0.5, 1); s.Append(o); o.p = float4(1, 1, 0.5, 1); s.Append(o);\n"
    "  o.p = float4(-1, -1, 0.5, 1); s.Append(o); o.p = float4(1, -1, 0.5, 1); s.Append(o);\n"
    "}\n";

/* Slot: that of the vertex buffer. */
static void Viewports(Test &T, bool Scissor, UINT Slot = 0)
{
    D3D11_VIEWPORT Views[16];
    D3D11_RECT Rects[16];

    T.Targets(64, 64);
    for (UINT i = 0; i < 16; ++i)
    {
        D3D11_VIEWPORT View = {(float)(i % 4 * 16 + 1), (float)(i / 4 * 16 + 2), (float)(4 + i % 5),
                               (float)(3 + i % 7), 0.0f, 1.0f};
        D3D11_RECT Rect = {(LONG)View.TopLeftX + 1, (LONG)View.TopLeftY + 1, (LONG)View.TopLeftX + 4,
                           (LONG)View.TopLeftY + 3};
        Views[i] = View;
        Rects[i] = Rect;
    }
    ID3DBlob *Code = NumberedVertices(T, 16);
    if (Slot)
    {
        const D3D11_INPUT_ELEMENT_DESC Element =
            {"ID", 0, DXGI_FORMAT_R32_UINT, Slot, 4, D3D11_INPUT_PER_VERTEX_DATA, 0};
        UINT Values[32], Stride = 8, Offset = 0;
        for (UINT i = 0; i < 32; ++i)
            Values[i] = i % 2 ? i / 2 + 1 : 0;
        ID3D11Buffer *Vertices = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Values, sizeof(Values));
        T.Layout(&Element, 1, Code);
        if (!T.Bad())
            T.Ctx->IASetVertexBuffers(Slot, 1, &Vertices, &Stride, &Offset);
    }
    T.Gs(ViewportGs);
    T.Ps(PsColor);
    T.Cull(D3D11_CULL_BACK, Scissor);
    if (T.Bad())
        return;
    T.Ctx->RSSetViewports(16, Views);
    T.Ctx->RSSetScissorRects(16, Rects);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(16);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 16; ++i)
    {
        if (Scissor)
            Expected.Rect(Rects[i].left, Rects[i].top, 3, 2, PIXEL(i + 1, 2, 3, 4));
        else
            Expected.Rect((UINT)Views[i].TopLeftX, (UINT)Views[i].TopLeftY, (UINT)Views[i].Width,
                          (UINT)Views[i].Height, PIXEL(i + 1, 2, 3, 4));
    }
    T.Expect(Expected);
}

static void ViewportArray(Test &T) { Viewports(T, false); }
static void ScissorArray(Test &T) { Viewports(T, true); }
static void ViewportArraySlot(Test &T) { Viewports(T, false, 11); }

/* Eleven vertex buffers, two of them with instance data, below slot 16. The driver has room for four. */
static void ViewportArrayBuffers(Test &T)
{
    enum { ATTRIBUTES = 10, ELEMENTS = 24, FIRST_VERTEX = 2, FIRST_INSTANCE = 3 };
    /* No two buffers share their slot, stride and offsets. */
    static const struct { UINT Slot, Stride, Offset, InElement; bool Instance; } Buffers[ATTRIBUTES] =
    {
        {1, 4, 4, 0, false}, {2, 8, 0, 4, false}, {3, 12, 8, 4, false}, {4, 16, 12, 0, false}, {5, 20, 4, 12, false},
        {7, 4, 16, 0, true}, {9, 24, 20, 8, false}, {11, 28, 8, 24, false}, {13, 8, 12, 4, true}, {15, 32, 36, 16, false},
    };
    D3D11_INPUT_ELEMENT_DESC Elements[ATTRIBUTES + 1] =
        {{"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
    D3D11_VIEWPORT Views[16];
    UINT Ids[ELEMENTS], Stride = sizeof(UINT), Offset = 0;

    T.Targets(64, 64);
    for (UINT i = 0; i < 16; ++i)
    {
        D3D11_VIEWPORT View = {(float)(i % 4 * 16 + 1), (float)(i / 4 * 16 + 2), (float)(4 + i % 5),
                               (float)(3 + i % 7), 0.0f, 1.0f};
        Views[i] = View;
    }
    for (UINT i = 0; i < ELEMENTS; ++i)
        Ids[i] = i;
    for (UINT i = 0; i < ATTRIBUTES; ++i)
    {
        D3D11_INPUT_ELEMENT_DESC Element = {"DATA", i, DXGI_FORMAT_R32_UINT, Buffers[i].Slot, Buffers[i].InElement,
            Buffers[i].Instance ? D3D11_INPUT_PER_INSTANCE_DATA : D3D11_INPUT_PER_VERTEX_DATA, Buffers[i].Instance ? 1U : 0U};
        Elements[i + 1] = Element;
    }
    /* Attribute a of element n holds 1000 * (a + 1) + n. Bit a of the color says that it arrived. */
    ID3DBlob *Code = T.Compile("vs_4_0",
        "struct VI { uint id : ID; uint a[10] : DATA; uint inst : SV_InstanceID; };\n"
        "struct VO { uint id : ID; uint good : GOOD; };\n"
        "VO main(VI v) {\n"
        "  VO o; o.id = v.id - 2 + v.inst * 8; o.good = 0;\n"
        "  [unroll] for (uint i = 0; i < 10; ++i)\n"
        "    o.good |= v.a[i] == 1000 * (i + 1) + (i == 5 || i == 8 ? v.inst + 3 : v.id) ? 1u << i : 0;\n"
        "  return o; }\n");
    T.Vs(Code);
    T.Layout(Elements, ATTRIBUTES + 1, Code);
    T.Gs("struct VO { uint id : ID; uint good : GOOD; };\n"
         "struct LO { float4 p : SV_Position; float4 c : COLOR; uint vp : SV_ViewportArrayIndex; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout TriangleStream<LO> s) {\n"
         "  LO o; uint i = v[0].id; o.vp = i; o.c = Color(i + 1, v[0].good & 255, v[0].good >> 8, 4);\n"
         "  o.p = float4(-1, 1, 0.5, 1); s.Append(o); o.p = float4(1, 1, 0.5, 1); s.Append(o);\n"
         "  o.p = float4(-1, -1, 0.5, 1); s.Append(o); o.p = float4(1, -1, 0.5, 1); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    ID3D11Buffer *First = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Ids, sizeof(Ids));
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 1, &First, &Stride, &Offset);
    for (UINT i = 0; i < ATTRIBUTES; ++i)
    {
        const UINT Words = (Buffers[i].Offset + Buffers[i].Stride * ELEMENTS) / sizeof(UINT);
        UINT *Data = (UINT *)T.Memory(Words * sizeof(UINT));

        if (T.Bad())
            return;
        for (UINT w = 0; w < Words; ++w)
            Data[w] = FILL;
        for (UINT n = 0; n < ELEMENTS; ++n)
            Data[(Buffers[i].Offset + n * Buffers[i].Stride + Buffers[i].InElement) / sizeof(UINT)] = 1000 * (i + 1) + n;
        ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data, Words * sizeof(UINT));
        if (T.Bad())
            return;
        T.Ctx->IASetVertexBuffers(Buffers[i].Slot, 1, &Buffer, &Buffers[i].Stride, &Buffers[i].Offset);
    }
    T.Ctx->RSSetViewports(16, Views);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Ctx->DrawInstanced(8, 2, FIRST_VERTEX, FIRST_INSTANCE);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 16; ++i)
        Expected.Rect((UINT)Views[i].TopLeftX, (UINT)Views[i].TopLeftY, (UINT)Views[i].Width, (UINT)Views[i].Height,
                      PIXEL(i + 1, 255, 3, 4));
    T.Expect(Expected);
}

static void ViewportAndLayer(Test &T)
{
    D3D11_VIEWPORT Views[4];

    T.Targets(32, 32, 1, 4);
    for (UINT i = 0; i < 4; ++i)
    {
        D3D11_VIEWPORT View = {(float)(i * 8), (float)(i * 4), 6.0f, 10.0f, 0.0f, 1.0f};
        Views[i] = View;
    }
    NumberedVertices(T, 4);
    T.Gs("struct VO { uint id : ID; };\n"
         "struct LO { float4 p : SV_Position; float4 c : COLOR; uint layer : SV_RenderTargetArrayIndex;\n"
         "            uint vp : SV_ViewportArrayIndex; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout TriangleStream<LO> s) {\n"
         "  LO o; uint i = v[0].id - 1; o.layer = 3 - i; o.vp = i; o.c = Color(i + 1, 5, 6, 7);\n"
         "  o.p = float4(-1, 1, 0.5, 1); s.Append(o); o.p = float4(1, 1, 0.5, 1); s.Append(o);\n"
         "  o.p = float4(-1, -1, 0.5, 1); s.Append(o); o.p = float4(1, -1, 0.5, 1); s.Append(o);\n"
         "}\n");
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->RSSetViewports(4, Views);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(4);
    for (UINT l = 0; l < 4 && !T.Bad(); ++l)
    {
        const UINT i = 3 - l;
        Pixels Expected = T.Image();
        Expected.Rect(i * 8, i * 4, 6, 10, PIXEL(i + 1, 5, 6, 7));
        T.Expect(Expected, 0, l);
    }
}

/* ---------------------------------------------- depth only and queries -- */

static const char RectGs[] =
    "struct VO { uint id : ID; };\n"
    "[maxvertexcount(4)]\n"
    "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
    "  GO o; o.c = Color(v[0].id, 20, 30, 40);\n"
    "  for (uint k = 0; k < 4; ++k) {\n"
    "    o.p = Corner(v[0].id * 8 + (k & 1) * 5, 4 + (k >> 1) * 7); s.Append(o); }\n"
    "}\n";

static void DepthOnly(Test &T)
{
    /* First draw writes depth 0.5 without a PS; the second, a full-target quad
     * at the same depth, then fails LESS exactly there. */
    T.Targets(32, 32);
    ID3D11DepthStencilView *Depth = T.Dsv(T.Texture(DXGI_FORMAT_D32_FLOAT, 32, 32, 1, D3D11_BIND_DEPTH_STENCIL));
    NumberedVertices(T, 2);
    T.Gs(RectGs);
    if (T.Bad())
        return;
    ID3D11RenderTargetView *View = T.TargetView(0);
    T.Ctx->ClearDepthStencilView(Depth, D3D11_CLEAR_DEPTH, 1.0f, 0);
    T.Ctx->OMSetRenderTargets(0, NULL, Depth);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(2);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
         "  GO o; o.c = Color(8 + v[0].id, 8, 7, 6);\n"
         "  for (uint k = 0; k < 4; ++k) { o.p = Corner((k & 1) * 32, (k >> 1) * 32); s.Append(o); }\n"
         "}\n");
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->OMSetRenderTargets(1, &View, Depth);
    T.Draw(1);
    Pixels Expected = T.Image(PIXEL(9, 8, 7, 6));
    for (UINT id = 1; id <= 2; ++id)
        Expected.Rect(id * 8, 4, 5, 7, CLEAR);
    T.Expect(Expected);
}

/* The vertex and the pixel shader each have their own view in t0. */
static void OwnViews(Test &T)
{
    static const UINT Ids[] = {0, 3, 1, 2}, Colors[] = {5, 6, 7, 8};
    static const UINT Values[] = {1, 2, 3};

    T.Targets(32, 32);
    ID3D11ShaderResourceView *First = T.BufferSrv(Ids, sizeof(Ids), DXGI_FORMAT_R32_UINT, 4);
    ID3D11ShaderResourceView *Second = T.BufferSrv(Colors, sizeof(Colors), DXGI_FORMAT_R32_UINT, 4);
    ID3DBlob *Code = T.Compile("vs_4_0",
        "Buffer<uint> b : register(t0);\n"
        "struct VO { uint id : ID; };\n"
        "VO main(uint id : ID) { VO o; o.id = b.Load(id); return o; }\n");
    T.Vs(Code);
    T.Ids(Code, Values, 3);
    T.Gs(RectGs);
    T.Ps("Buffer<uint> b : register(t0);\n"
         "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target {\n"
         "  uint id = (uint)(c.r * 255 + 0.5); return Color(id, b.Load(id), 30, 40); }\n");
    if (T.Bad())
        return;
    T.Ctx->VSSetShaderResources(0, 1, &First);
    T.Ctx->PSSetShaderResources(0, 1, &Second);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(3);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= 3; ++id)
        Expected.Rect(id * 8, 4, 5, 7, PIXEL(id, Colors[id], 30, 40));
    T.Expect(Expected);
}

static void Occlusion(Test &T)
{
    UINT64 Samples = ~0ULL;

    T.Targets(32, 32);
    NumberedVertices(T, 3);
    T.Gs(RectGs);
    T.Ps(PsColor);
    ID3D11Query *Query = T.Query(D3D11_QUERY_OCCLUSION);
    if (T.Bad())
        return;
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Ctx->Begin(Query);
    T.Draw(3);
    T.Ctx->End(Query);
    /* The third rectangle ends at x = 29. */
    if (T.Data(Query, &Samples, sizeof(Samples)) && Samples != 3 * 5 * 7)
        T.Fail("occlusion query returned %I64u samples, expected %u", Samples, 3 * 5 * 7);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= 3; ++id)
        Expected.Rect(id * 8, 4, 5, 7, PIXEL(id, 20, 30, 40));
    T.Expect(Expected);
}

const Case GeometryCases[] =
{
    {"gs_point_list", GATE_POINT_GS, PointList, "input order and SV_PrimitiveID, point list"},
    {"gs_line_list", GS, LineList, "same, line list"},
    {"gs_line_strip", GS, LineStrip, "same, line strip"},
    {"gs_triangle_list", GS, TriangleList, "same, triangle list"},
    {"gs_triangle_strip", GS, TriangleStrip, "same, triangle strip"},
    {"gs_lineadj_list", GS, LineListAdj, "same, line list with adjacency"},
    {"gs_lineadj_strip", GS, LineStripAdj, "same, line strip with adjacency"},
    {"gs_triadj_list", GS, TriangleListAdj, "same, triangle list with adjacency"},
    {"gs_triadj_strip_single", GS, TriangleStripAdj1, "same, adjacency strip of one triangle"},
    {"gs_triadj_strip_odd", GS, TriangleStripAdj, "same, adjacency strip of 5 triangles"},
    {"gs_triadj_strip_even", GS, TriangleStripAdjEven, "same, adjacency strip of 6 triangles"},
    {"gs_out_triangles", GATE_POINT_GS, OutputTriangles, "triangle strip output, cut, back-face culling"},
    {"gs_out_lines", GATE_POINT_GS, OutputLines, "line strip output, cut"},
    {"gs_winding_list", GS, WindingList, "triangle list keeps its winding"},
    {"gs_winding_strip", GS, WindingStrip, "triangle strip keeps its winding"},
    {"gs_emit_branch", GATE_POINT_GS, EmitBranch, "emit in a data-dependent loop and branch"},
    {"gs_emit_cut", GATE_POINT_GS, EmitCut, "emit and cut in nested loops"},
    {"gs_emit_17", GATE_POINT_GS, Emit17, "17 output vertices"},
    {"gs_emit_64", GATE_POINT_GS, Emit64, "64 output vertices"},
    {"gs_emit_128", GATE_POINT_GS, Emit128, "128 output vertices, 1024 scalars"},
    {"gs_constant_buffers", GS, ConstantBuffers, "constant buffers in b0 and b13, dynamic index"},
    {"gs_textures", GS, Textures, "Load, SampleLevel, typed buffer, GetDimensions"},
    {"gs_mrt", GS, MultipleTargets, "eight color targets"},
    {"gs_indexed", GS, Indexed, "16-bit indices with start and base vertex"},
    {"gs_indexed_cut", GS, IndexedCut, "32-bit indices with a strip cut"},
    {"gs_instanced", GS, DrawInstanced, "instance data, SV_InstanceID, start instance"},
    {"gs_indexed_instanced", GS, DrawIndexedInstanced, "same with indices"},
    {"gs_passed_ids", GS, PassedIds, "SV_VertexID and SV_InstanceID passed on by the VS"},
    {"gs_missing_inputs", GATE_POINT_GS, MissingInputs, "GS inputs that the VS does not write are zero"},
    {"gs_primitive_id_out", GS, PrimitiveId, "SV_PrimitiveID from GS to PS"},
    {"gs_no_input", GATE_POINT_GS, NoInput, "GS that reads only SV_PrimitiveID"},
    {"gs_layers", GATE_POINT_GS, Layers, "SV_RenderTargetArrayIndex, six slices"},
    {"gs_layers_mrt", GS, LayersMrt, "same with two targets"},
    {"gs_layers_depth", GATE_POINT_GS, LayersZ, "same with a depth array"},
    {"gs_layers_stencil", GATE_POINT_GS, LayersStencil, "same with stencil, one record for each layer"},
    {"gs_shadow_cube", GATE_POINT_GS, ShadowCube, "depth and stencil of a cube in one draw, read back as array and cube"},
    {"gs_shadow_cascades", GATE_POINT_GS, ShadowCascades, "same for three of five slices"},
    {"gs_viewports", GATE_POINT_GS, ViewportArray, "SV_ViewportArrayIndex, 16 viewports"},
    {"gs_scissors", GATE_POINT_GS, ScissorArray, "same with 16 scissor rectangles"},
    {"gs_viewports_high_slot", GATE_POINT_GS, ViewportArraySlot, "same with a vertex buffer in slot 11"},
    {"gs_viewports_buffers", GATE_POINT_GS | GATE_SRV_EXT, ViewportArrayBuffers, "same with eleven vertex buffers"},
    {"gs_viewport_and_layer", GATE_POINT_GS, ViewportAndLayer, "both indices at once"},
    {"gs_depth_only", GATE_POINT_GS, DepthOnly, "no pixel shader, depth writes"},
    {"gs_own_views", GATE_POINT_GS, OwnViews, "different views in t0 of the vertex and pixel shader"},
    {"gs_occlusion", GATE_POINT_GS, Occlusion, "occlusion query around a GS draw"},
};
const UINT GeometryCaseCount = ARRAYSIZE(GeometryCases);
