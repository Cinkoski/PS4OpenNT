/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Stream output buffers, append, overflow, DrawAuto and queries
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Feature level 10 allows either one buffer with many elements or several
 * buffers with one element each; strides exist only in the first form.
 */
#include "test.h"
#include "primitives.h"

/* DATA depends on the ID alone, so that the expected words are exact. */
static const char SoVs[] =
    "struct VO { float4 p : SV_Position; uint id : ID; float2 a : DATA0; float3 b : DATA1; };\n"
    "VO main(uint id : ID) {\n"
    "  VO o; o.p = Center(id, id * 2); o.id = id;\n"
    "  o.a = float2(id, id * 0.5); o.b = float3(id + 100, id + 200, id + 300);\n"
    "  return o; }\n";

static UINT Float(float Value)
{
    UINT Bits;
    memcpy(&Bits, &Value, sizeof(Bits));
    return Bits;
}

static const D3D11_SO_DECLARATION_ENTRY OneBuffer[] =
{
    {0, "DATA", 0, 0, 2, 0},
    {0, "ID", 0, 0, 1, 0},
    {0, "DATA", 1, 1, 2, 0},
};
#define ONE_BUFFER_WORDS 5

static UINT *OneBufferVertex(UINT *Out, UINT Id)
{
    *Out++ = Float((float)Id);
    *Out++ = Float(Id * 0.5f);
    *Out++ = Id;
    *Out++ = Float(Id + 200.0f);
    *Out++ = Float(Id + 300.0f);
    return Out;
}

static UINT *Filled(Test &T, UINT Words)
{
    UINT *Result = (UINT *)T.Memory(Words * sizeof(UINT));

    for (UINT i = 0; i < Words; ++i)
        Result[i] = FILL;
    return Result;
}

/* Vertex shader stream output of IDs 1..Vertices; returns the VS bytecode. */
static ID3DBlob *VertexStage(Test &T, UINT Vertices)
{
    UINT Values[64];
    ID3DBlob *Code = T.Compile("vs_4_0", SoVs);

    for (UINT i = 0; i < Vertices; ++i)
        Values[i] = i + 1;
    T.Vs(Code);
    T.Ids(Code, Values, Vertices);
    return Code;
}

static void Bind(Test &T, UINT Count, ID3D11Buffer *const *Buffers, const UINT *Offsets)
{
    if (!T.Bad())
        T.Ctx->SOSetTargets(Count, Buffers, Offsets);
}

static void Unbind(Test &T)
{
    if (!T.Bad())
        T.Ctx->SOSetTargets(0, NULL, NULL);
}

/* ------------------------------------------------------ vertex shaders -- */

static void VsTopology(Test &T, D3D11_PRIMITIVE_TOPOLOGY Topology, UINT Vertices)
{
    static const UINT Stride = ONE_BUFFER_WORDS * 4, Offset = 0;
    const UINT Count = PrimitiveCount(Topology, Vertices), Size = PrimitiveSize(Topology);
    /* Adjacent vertices are not written. */
    const UINT Written = Size == 6 ? 3 : Size == 4 ? 2 : Size;
    const UINT Words = Count * Written * ONE_BUFFER_WORDS + 8;
    UINT *Expected = Filled(T, Words), *Out = Expected;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4);

    T.Gs(VertexStage(T, Vertices), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(Topology);
    T.Draw(Vertices);
    Unbind(T);
    for (UINT i = 0; i < Count; ++i)
    {
        UINT v[6];
        PrimitiveVertices(Topology, i, Count, v);
        for (UINT j = 0; j < Written; ++j)
            Out = OneBufferVertex(Out, 1 + v[Size == 6 ? 2 * j : Size == 4 ? 1 + j : j]);
    }
    T.ExpectWords("buffer", Buffer, Expected, Words);
}

static void VsPoints(Test &T) { VsTopology(T, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST, 9); }
static void VsLineStrip(Test &T) { VsTopology(T, D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP, 7); }
static void VsTriangleList(Test &T) { VsTopology(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 11); }
static void VsTriangleStrip(Test &T) { VsTopology(T, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, 8); }

static void VsStride(Test &T)
{
    /* 12 bytes per vertex remain unwritten, as do 16 bytes before the offset. */
    static const UINT Stride = 32, Offset = 16;
    const UINT Words = 4 + 5 * 8 + 4;
    UINT *Expected = Filled(T, Words);
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4);

    T.Gs(VertexStage(T, 5), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(5);
    Unbind(T);
    for (UINT i = 0; i < 5; ++i)
        OneBufferVertex(Expected + 4 + i * 8, i + 1);
    T.ExpectWords("buffer", Buffer, Expected, Words);
}

static void VsIndexedInstanced(Test &T)
{
    static const UINT Indices[] = {4, 0, 3, 1}, Stride = ONE_BUFFER_WORDS * 4, Offset = 0;
    const UINT Words = 2 * 3 * 2 * ONE_BUFFER_WORDS + 4;
    UINT *Expected = Filled(T, Words), *Out = Expected;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4);
    ID3D11Buffer *Index = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));

    T.Gs(VertexStage(T, 8), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    if (T.Bad())
        return;
    T.Ctx->IASetIndexBuffer(Index, DXGI_FORMAT_R32_UINT, 0);
    T.Ctx->DrawIndexedInstanced(4, 2, 0, 2, 0);
    Unbind(T);
    for (UINT n = 0; n < 2; ++n)
        for (UINT i = 0; i < 3; ++i)
            for (UINT j = 0; j < 2; ++j)
                Out = OneBufferVertex(Out, Indices[i + j] + 2 + 1);
    T.ExpectWords("buffer", Buffer, Expected, Words);
}

static void Append(Test &T)
{
    /* Two buffers in turn; ~0 continues after the last write of each. */
    static const struct
    {
        UINT Buffer, Offset, First, Count;
    } Writes[] =
    {
        {0, 8, 0, 2}, {1, 20, 2, 1}, {0, ~0U, 3, 3}, {0, ~0U, 6, 1}, {1, ~0U, 7, 2}, {0, 4 * 5 * 6 + 8, 9, 1},
    };
    static const UINT Stride = ONE_BUFFER_WORDS * 4;
    const UINT Words = 48;
    UINT Position[2] = {};
    UINT *Expected[2] = {Filled(T, Words), Filled(T, Words)};
    ID3D11Buffer *Buffers[2] = {T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4),
                                T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4)};

    T.Gs(VertexStage(T, 10), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    for (UINT w = 0; w < ARRAYSIZE(Writes); ++w)
    {
        const UINT b = Writes[w].Buffer;

        Bind(T, 1, &Buffers[b], &Writes[w].Offset);
        T.Draw(Writes[w].Count, Writes[w].First);
        if (Writes[w].Offset != ~0U)
            Position[b] = Writes[w].Offset / 4;
        for (UINT i = 0; i < Writes[w].Count; ++i, Position[b] += ONE_BUFFER_WORDS)
            OneBufferVertex(Expected[b] + Position[b], Writes[w].First + i + 1);
    }
    /* Without a new bind the next draw continues too. */
    T.Draw(1, 0);
    OneBufferVertex(Expected[0] + Position[0], 1);
    Unbind(T);
    T.ExpectWords("buffer 0", Buffers[0], Expected[0], Words);
    T.ExpectWords("buffer 1", Buffers[1], Expected[1], Words);
}

static void Overflow(Test &T)
{
    /* Room for 8 of 9 vertices: the third triangle must not be written at all. */
    static const UINT Stride = ONE_BUFFER_WORDS * 4, Offset = 0;
    const UINT Words = 8 * ONE_BUFFER_WORDS;
    UINT *Expected = Filled(T, Words), *Out = Expected;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4);

    T.Gs(VertexStage(T, 9), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    T.Draw(9);
    Unbind(T);
    for (UINT i = 0; i < 6; ++i)
        Out = OneBufferVertex(Out, i + 1);
    T.ExpectWords("buffer", Buffer, Expected, Words);
}

/* --------------------------------------------------------- four buffers -- */

static const D3D11_SO_DECLARATION_ENTRY FourBuffers[] =
{
    {0, "ID", 0, 0, 1, 0},
    {0, "DATA", 0, 0, 2, 1},
    {0, "DATA", 1, 0, 3, 2},
    {0, "SV_Position", 0, 0, 4, 3},
};

static void FourVertex(const Test &T, UINT *const Out[4], UINT Vertex, UINT Id)
{
    Out[0][Vertex] = Id;
    Out[1][Vertex * 2] = Float((float)Id);
    Out[1][Vertex * 2 + 1] = Float(Id * 0.5f);
    for (UINT i = 0; i < 3; ++i)
        Out[2][Vertex * 3 + i] = Float(Id + 100.0f * (i + 1));
    Out[3][Vertex * 4] = Float((Id + 0.5f) / (T.W / 2.0f) - 1);
    Out[3][Vertex * 4 + 1] = Float(1 - (Id * 2 + 0.5f) / (T.H / 2.0f));
    Out[3][Vertex * 4 + 2] = Float(0.5f);
    Out[3][Vertex * 4 + 3] = Float(1.0f);
}

static void Four(Test &T, UINT Vertices, const UINT *Offsets, const UINT Bytes[4], UINT Written)
{
    ID3D11Buffer *Buffers[4];
    UINT *Expected[4], *Out[4];
    char Name[] = "buffer 0";

    for (UINT i = 0; i < 4; ++i)
    {
        Buffers[i] = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Bytes[i]);
        Expected[i] = Filled(T, Bytes[i] / 4);
        Out[i] = Expected[i] + Offsets[i] / 4;
    }
    T.Gs(VertexStage(T, Vertices), FourBuffers, ARRAYSIZE(FourBuffers), NULL, 0);
    Bind(T, 4, Buffers, Offsets);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    T.Draw(Vertices);
    Unbind(T);
    for (UINT i = 0; i < Written; ++i)
        FourVertex(T, Out, i, i + 1);
    for (UINT i = 0; i < 4; ++i, ++Name[7])
        T.ExpectWords(Name, Buffers[i], Expected[i], Bytes[i] / 4);
}

static void FourPlain(Test &T)
{
    static const UINT Offsets[4] = {0, 0, 0, 0}, Bytes[4] = {64, 128, 192, 256};
    Four(T, 10, Offsets, Bytes, 10);
}

static void FourOffsets(Test &T)
{
    static const UINT Offsets[4] = {4, 16, 0, 32}, Bytes[4] = {64, 128, 192, 256};
    Four(T, 10, Offsets, Bytes, 10);
}

static void FourOverflow(Test &T)
{
    /* Buffer 2 holds 7 vertices, so every buffer stops after three lines. */
    static const UINT Offsets[4] = {0, 0, 0, 0}, Bytes[4] = {64, 128, 7 * 12, 256};
    Four(T, 10, Offsets, Bytes, 6);
}

/* ------------------------------------------------------------- DrawAuto -- */

static const D3D11_SO_DECLARATION_ENTRY Drawable[] =
{
    {0, "SV_Position", 0, 0, 4, 0},
    {0, "ID", 0, 0, 1, 0},
};

static void DrawAutoCase(Test &T, UINT First, UINT Second, UINT VertexOffset, bool Geometry = false)
{
    static const D3D11_INPUT_ELEMENT_DESC Elements[] =
    {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    static const UINT Stride = 20, Zero = 0, Continue = ~0U;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER, 20 * 32);

    T.Targets(32, 32);
    T.Gs(VertexStage(T, First + Second), Drawable, ARRAYSIZE(Drawable), &Stride, 1);
    Bind(T, 1, &Buffer, &Zero);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(First);
    if (Second)
    {
        Unbind(T);
        Bind(T, 1, &Buffer, &Continue);
        T.Draw(Second, First);
    }
    Unbind(T);

    ID3DBlob *Code = T.Compile("vs_4_0", Geometry ?
        "struct VO { uint id : ID; };\n"
        "VO main(float4 p : POSITION, uint id : ID) { VO o; o.id = id; return o; }\n" :
        "GO main(float4 p : POSITION, uint id : ID) { GO o; o.p = p; o.c = Color(id, 1, 2, 3); return o; }\n");
    T.Vs(Code);
    T.Layout(Elements, 2, Code);
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->GSSetShader(NULL, NULL, 0);
    if (Geometry)
        T.Gs("struct VO { uint id : ID; };\n"
             "[maxvertexcount(1)]\n"
             "void main(point VO v[1], inout PointStream<GO> s) {\n"
             "  GO o; o.p = Center(v[0].id, v[0].id * 2); o.c = Color(v[0].id, 1, 2, 3); s.Append(o); }\n");
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &VertexOffset);
    T.Ctx->DrawAuto();
    Pixels Expected = T.Image();
    for (UINT id = 1 + VertexOffset / Stride; id <= First + Second; ++id)
        Expected.At(id, id * 2) = PIXEL(id, 1, 2, 3);
    T.Expect(Expected);
}

static void DrawAuto(Test &T) { DrawAutoCase(T, 12, 0, 0); }
static void DrawAutoAppend(Test &T) { DrawAutoCase(T, 5, 7, 0); }
static void DrawAutoOffset(Test &T) { DrawAutoCase(T, 12, 0, 60); }
static void DrawAutoGs(Test &T) { DrawAutoCase(T, 5, 7, 60, true); }

/* ----------------------------------------------------- geometry shaders -- */

/* ID n emits a strip of 3 + n % 3 vertices in row n. */
static const char SoGs[] =
    "struct VO { float4 p : SV_Position; uint id : ID; float2 a : DATA0; float3 b : DATA1; };\n"
    "struct SOUT { float4 p : SV_Position; uint2 tag : TAG; float4 c : COLOR; };\n"
    "[maxvertexcount(5)]\n"
    "void main(point VO v[1], inout TriangleStream<SOUT> s) {\n"
    "  SOUT o; uint id = v[0].id; o.c = Color(id, 20, 30, 40);\n"
    "  for (uint k = 0; k < 3 + id % 3; ++k) {\n"
    "    o.p = Corner((k >> 1) * 4 + (k & 1) * 4, id * 4 + (k & 1) * 3);\n"
    "    o.tag = uint2(id, k); s.Append(o); }\n"
    "}\n";
static const D3D11_SO_DECLARATION_ENTRY TagEntry[] = {{0, "TAG", 0, 0, 2, 0}};

static UINT GsExpected(UINT *Out, UINT Points)
{
    UINT Vertices = 0;

    for (UINT id = 1; id <= Points; ++id)
        for (UINT i = 0; i < 1 + id % 3; ++i)
        {
            UINT v[6];
            PrimitiveVertices(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, i, 1 + id % 3, v);
            for (UINT j = 0; j < 3; ++j, ++Vertices)
            {
                *Out++ = id;
                *Out++ = v[j];
            }
        }
    return Vertices;
}

static void Geometry(Test &T, bool Raster, bool Buffered)
{
    static const UINT Offset = 0, Stride = 8;
    const UINT Words = 2 * 3 * 16 + 8;
    UINT *Expected = Filled(T, Words);
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Words * 4);

    if (Raster)
        T.Targets(32, 32);
    VertexStage(T, 6);
    T.Gs(T.Compile("gs_4_0", SoGs), TagEntry, 1, &Stride, 1);
    if (Raster)
    {
        T.Ps("float4 main(float4 p : SV_Position, uint2 t : TAG, float4 c : COLOR) : SV_Target { return c; }\n");
        T.Cull(D3D11_CULL_NONE);
    }
    if (Buffered)
        Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(6);
    Unbind(T);
    if (Buffered)
        GsExpected(Expected, 6);
    T.ExpectWords("buffer", Buffer, Expected, Words);
    if (!Raster || T.Bad())
        return;

    /* Coverage of pixel centers by the triangles of the strips. */
    Pixels Image = T.Image();
    for (UINT id = 1; id <= 6; ++id)
        for (UINT i = 0; i < 1 + id % 3; ++i)
        {
            float x[3], y[3];
            for (UINT j = 0; j < 3; ++j)
            {
                x[j] = (float)(((i + j) >> 1) * 4 + ((i + j) & 1) * 4);
                y[j] = (float)(id * 4 + ((i + j) & 1) * 3);
            }
            for (UINT py = 0; py < T.H; ++py)
                for (UINT px = 0; px < T.W; ++px)
                {
                    UINT Positive = 0, Negative = 0;
                    for (UINT j = 0; j < 3; ++j)
                    {
                        const UINT n = (j + 1) % 3;
                        const float Edge = (x[n] - x[j]) * (py + 0.5f - y[j]) - (y[n] - y[j]) * (px + 0.5f - x[j]);
                        Positive += Edge > 0;
                        Negative += Edge < 0;
                    }
                    if (Positive == 3 || Negative == 3)
                        Image.At(px, py) = PIXEL(id, 20, 30, 40);
                }
        }
    T.Expect(Image);
}

static void GsOnly(Test &T) { Geometry(T, false, true); }
static void GsRaster(Test &T) { Geometry(T, true, true); }
static void GsNoBuffer(Test &T) { Geometry(T, true, false); }

static void GsFourBuffers(Test &T)
{
    static const D3D11_SO_DECLARATION_ENTRY Entries[] =
    {
        {0, "A", 0, 0, 1, 0}, {0, "A", 1, 0, 2, 1}, {0, "A", 2, 0, 3, 2}, {0, "A", 3, 0, 4, 3},
    };
    static const UINT Offsets[4] = {0, 8, 0, 16};
    ID3D11Buffer *Buffers[4];
    UINT *Expected[4];
    char Name[] = "buffer 0";

    for (UINT i = 0; i < 4; ++i)
    {
        Buffers[i] = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, 512);
        Expected[i] = Filled(T, 128);
    }
    VertexStage(T, 6);
    T.Gs(T.Compile("gs_4_0",
         "struct VO { float4 p : SV_Position; uint id : ID; float2 a : DATA0; float3 b : DATA1; };\n"
         "struct SOUT { uint a : A0; uint2 b : A1; uint3 c : A2; uint4 d : A3; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout PointStream<SOUT> s) {\n"
         "  for (uint k = 0; k < v[0].id % 5; ++k) {\n"
         "    SOUT o; uint n = v[0].id * 16 + k;\n"
         "    o.a = n; o.b = n + uint2(100, 200); o.c = n + uint3(300, 400, 500);\n"
         "    o.d = n + uint4(600, 700, 800, 900); s.Append(o); }\n"
         "}\n"), Entries, ARRAYSIZE(Entries), NULL, 0);
    Bind(T, 4, Buffers, Offsets);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(6);
    Unbind(T);
    UINT Vertex = 0;
    for (UINT id = 1; id <= 6; ++id)
        for (UINT k = 0; k < id % 5; ++k, ++Vertex)
        {
            UINT Value = 0;
            for (UINT b = 0; b < 4; ++b)
                for (UINT c = 0; c <= b; ++c, Value += 100)
                    Expected[b][Offsets[b] / 4 + Vertex * (b + 1) + c] = id * 16 + k + Value;
        }
    for (UINT i = 0; i < 4; ++i, ++Name[7])
        T.ExpectWords(Name, Buffers[i], Expected[i], 128);
}

/* PrimitiveId: the pixel shader reads what only a draw without stream output has. */
static void RasterizedVs(Test &T, UINT Bytes, bool PrimitiveId)
{
    static const UINT Stride = 20, Offset = 0;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Bytes);
    UINT *Expected = Filled(T, 5 * 12);
    static const char Source[] =
        "struct VO { float4 p : SV_Position; float4 c : COLOR; uint id : ID; };\n"
        "VO main(uint id : ID) { VO o; o.p = Center(id, id * 2); o.c = Color(id, 4, 5, 6); o.id = id; return o; }\n";
    static const D3D11_SO_DECLARATION_ENTRY Entries[] = {{0, "ID", 0, 0, 1, 0}, {0, "SV_Position", 0, 0, 4, 0}};
    static const UINT Values[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", Source);
    T.Vs(Code);
    T.Ids(Code, Values, 10);
    T.Gs(Code, Entries, 2, &Stride, 1);
    T.Ps(PrimitiveId ?
         "float4 main(float4 p : SV_Position, uint id : SV_PrimitiveID) : SV_Target { return Color(id, 4, 5, 6); }\n" :
         PsColor);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(10);
    Unbind(T);
    Pixels Image = T.Image();
    for (UINT i = 0; i < 10; ++i)
    {
        const UINT id = i + 1;
        Image.At(id, id * 2) = PIXEL(PrimitiveId ? i : id, 4, 5, 6);
        if ((i + 1) * Stride > Bytes)
            continue;
        Expected[i * 5] = id;
        Expected[i * 5 + 1] = Float((id + 0.5f) / 16 - 1);
        Expected[i * 5 + 2] = Float(1 - (id * 2 + 0.5f) / 16);
        Expected[i * 5 + 3] = Float(0.5f);
        Expected[i * 5 + 4] = Float(1.0f);
    }
    T.ExpectWords("buffer", Buffer, Expected, Bytes / 4);
    T.Expect(Image);
}

static void VsRaster(Test &T) { RasterizedVs(T, 20 * 12, false); }
static void VsRasterPrimitiveId(Test &T) { RasterizedVs(T, 20 * 12, true); }
static void VsRasterSmallBuffer(Test &T) { RasterizedVs(T, 16, false); }

/* The vertex shader takes the values that it writes from a view. */
static void VsReadsView(Test &T)
{
    static const UINT Stride = 4, Offset = 0;
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "ID", 0, 0, 1, 0}};
    static const UINT Values[] = {1, 2, 3, 4, 5, 6};
    static const UINT Words[] = {90, 81, 72, 63, 54, 45, 36, 27};
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, 32);
    UINT *Expected = Filled(T, 8);
    ID3D11ShaderResourceView *View = T.BufferSrv(Words, sizeof(Words), DXGI_FORMAT_R32_UINT, 8);
    ID3DBlob *Code = T.Compile("vs_4_0",
        "Buffer<uint> b : register(t3);\n"
        "struct VO { float4 p : SV_Position; uint id : ID; };\n"
        "VO main(uint id : ID) { VO o; o.p = Center(id, id); o.id = b.Load(id); return o; }\n");

    T.Vs(Code);
    T.Ids(Code, Values, 6);
    T.Gs(Code, Entry, 1, &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return;
    T.Ctx->VSSetShaderResources(3, 1, &View);
    T.Draw(6);
    Unbind(T);
    for (UINT i = 0; i < 6; ++i)
        Expected[i] = Words[i + 1];
    T.ExpectWords("buffer", Buffer, Expected, 8);
}

/* ---------------------------- rasterized geometry with other pipeline state -- */

/* ID n makes a rectangle of 5 x 7 pixels at x = 8 n, y = 4. */
static const char RectGs[] =
    "#ifndef EXTRA\n"
    "#define EXTRA\n"
    "#define BODY\n"
    "#endif\n"
    "struct VO { float4 p : SV_Position; uint id : ID; float2 a : DATA0; float3 b : DATA1; };\n"
    "struct RO { float4 p : SV_Position; float4 c : COLOR; uint tag : TAG; EXTRA };\n"
    "[maxvertexcount(4)]\n"
    "void main(point VO v[1], inout TriangleStream<RO> s) {\n"
    "  RO o; uint id = v[0].id; o.c = Color(id, 20, 30, 40);\n"
    "  for (uint k = 0; k < 4; ++k) {\n"
    "    o.p = Corner(id * 8 + (k & 1) * 5, 4 + (k >> 1) * 7); o.tag = id * 256 + k; BODY s.Append(o); }\n"
    "}\n";
#define RECT_WORDS 32

/* Binds the shader and a buffer for its tags. */
static ID3D11Buffer *BindRects(Test &T, UINT Points, const char *Extra, const char *Body)
{
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "TAG", 0, 0, 1, 0}};
    static const UINT Stride = 4, Offset = 0;
    const D3D_SHADER_MACRO Macros[] = {{"EXTRA", Extra}, {"BODY", Body}, {}};
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, RECT_WORDS * 4);

    VertexStage(T, Points);
    T.Gs(T.Compile("gs_4_0", RectGs, Extra ? Macros : NULL), Entry, 1, &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    return Buffer;
}

static void ExpectRects(Test &T, ID3D11Buffer *Buffer, UINT Points)
{
    UINT *Expected = Filled(T, RECT_WORDS), *Out = Expected;

    for (UINT id = 1; id <= Points; ++id)
        for (UINT i = 0; i < 2; ++i)
        {
            UINT v[6];
            PrimitiveVertices(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, i, 2, v);
            for (UINT j = 0; j < 3; ++j)
                *Out++ = id * 256 + v[j];
        }
    T.ExpectWords("buffer", Buffer, Expected, RECT_WORDS);
}

static void GsMrt(Test &T)
{
    T.Targets(32, 32, 2);
    ID3D11Buffer *Buffer = BindRects(T, 3, NULL, NULL);
    T.Ps("struct PO { float4 a : SV_Target0; float4 b : SV_Target1; };\n"
         "PO main(float4 p : SV_Position, float4 c : COLOR) { PO o; o.a = c; o.b = c.wzyx; return o; }\n");
    T.Draw(3);
    Unbind(T);
    ExpectRects(T, Buffer, 3);
    Pixels First = T.Image(), Second = T.Image();
    for (UINT id = 1; id <= 3; ++id)
    {
        First.Rect(id * 8, 4, 5, 7, PIXEL(id, 20, 30, 40));
        Second.Rect(id * 8, 4, 5, 7, PIXEL(40, 30, 20, id));
    }
    T.Expect(First, 0);
    T.Expect(Second, 1);
}

static void GsLayers(Test &T)
{
    T.Targets(32, 32, 1, 4);
    ID3D11Buffer *Buffer = BindRects(T, 3, "uint l : SV_RenderTargetArrayIndex;", "o.l = id;");
    T.Ps(PsColor);
    T.Draw(3);
    Unbind(T);
    ExpectRects(T, Buffer, 3);
    for (UINT l = 0; l < 4 && !T.Bad(); ++l)
    {
        Pixels Expected = T.Image();
        if (l)
            Expected.Rect(l * 8, 4, 5, 7, PIXEL(l, 20, 30, 40));
        T.Expect(Expected, 0, l);
    }
}

/* The centers of the last two pixel columns have a negative distance. */
static void GsClipDistance(Test &T)
{
    T.Targets(32, 32);
    ID3D11Buffer *Buffer = BindRects(T, 3, "float d : SV_ClipDistance0;", "o.d = 3 - (k & 1) * 5.0;");
    T.Ps(PsColor);
    T.Draw(3);
    Unbind(T);
    ExpectRects(T, Buffer, 3);
    Pixels Expected = T.Image();
    for (UINT id = 1; id <= 3; ++id)
        Expected.Rect(id * 8, 4, 3, 7, PIXEL(id, 20, 30, 40));
    T.Expect(Expected);
}

/* Without a pixel shader the rectangles reach only the depth test, if there is one. A full-target
 * quad at the same depth then fails LESS where they are. */
static void DepthTarget(Test &T, bool Enable)
{
    D3D11_DEPTH_STENCIL_DESC Desc = {};
    ID3D11DepthStencilState *Off = NULL;

    T.Targets(32, 32);
    ID3D11DepthStencilView *Depth = T.Dsv(T.Texture(DXGI_FORMAT_D32_FLOAT, 32, 32, 1, D3D11_BIND_DEPTH_STENCIL));
    ID3D11Buffer *Buffer = BindRects(T, 2, NULL, NULL);
    Desc.DepthFunc = D3D11_COMPARISON_LESS;
    if (T.Bad() || !T.Check(T.Dev->CreateDepthStencilState(&Desc, &Off), "CreateDepthStencilState"))
        return;
    T.Own(Off);
    ID3D11RenderTargetView *View = T.TargetView(0);
    T.Ctx->ClearDepthStencilView(Depth, D3D11_CLEAR_DEPTH, 1.0f, 0);
    T.Ctx->OMSetRenderTargets(0, NULL, Depth);
    T.Ctx->OMSetDepthStencilState(Enable ? NULL : Off, 0);
    T.Draw(2);
    Unbind(T);
    ExpectRects(T, Buffer, 2);
    T.Gs("struct VO { float4 p : SV_Position; uint id : ID; float2 a : DATA0; float3 b : DATA1; };\n"
         "[maxvertexcount(4)]\n"
         "void main(point VO v[1], inout TriangleStream<GO> s) {\n"
         "  GO o; o.c = Color(8 + v[0].id, 8, 7, 6);\n"
         "  for (uint k = 0; k < 4; ++k) { o.p = Corner((k & 1) * 32, (k >> 1) * 32); s.Append(o); }\n"
         "}\n");
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->OMSetDepthStencilState(NULL, 0);
    T.Ctx->OMSetRenderTargets(1, &View, Depth);
    T.Draw(1);
    Pixels Expected = T.Image(PIXEL(9, 8, 7, 6));
    for (UINT id = 1; id <= 2 && Enable; ++id)
        Expected.Rect(id * 8, 4, 5, 7, CLEAR);
    T.Expect(Expected);
}

static void GsDepthOnly(Test &T) { DepthTarget(T, true); }
static void GsNoDepthTest(Test &T) { DepthTarget(T, false); }

/* The written buffer feeds a vertex shader through an SRV in the same batch. */
static void ReadBack(Test &T)
{
    static const UINT Stride = 4, Offset = 0;
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "ID", 0, 0, 1, 0}};
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_SHADER_RESOURCE, 64);

    Desc.Format = DXGI_FORMAT_R32_UINT;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    Desc.Buffer.NumElements = 16;
    ID3D11ShaderResourceView *View = T.Srv(Buffer, &Desc);
    T.Targets(32, 32);
    T.Gs(VertexStage(T, 16), Entry, 1, &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(16);
    Unbind(T);
    T.Vs("Buffer<uint> b : register(t0);\n"
         "GO main(uint i : SV_VertexID) { GO o; o.p = Center(i, 3); o.c = Color(b.Load(15 - i), 7, 8, 9); return o; }\n");
    T.Ps(PsColor);
    if (T.Bad())
        return;
    T.Ctx->GSSetShader(NULL, NULL, 0);
    T.Ctx->IASetInputLayout(NULL);
    T.Ctx->VSSetShaderResources(0, 1, &View);
    T.Draw(16);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 16; ++i)
        Expected.At(i, 3) = PIXEL(16 - i, 7, 8, 9);
    T.Expect(Expected);
}

/* -------------------------------------------------------------- queries -- */

/* Two draws of 3 and 2 triangles; the buffer has room for Capacity of them. */
static void Counters(Test &T, UINT Capacity, bool Predicate)
{
    static const UINT Stride = ONE_BUFFER_WORDS * 4, Offset = 0;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Capacity * 3 * Stride);
    ID3D11Query *Query = T.Query(Predicate ? D3D11_QUERY_SO_OVERFLOW_PREDICATE : D3D11_QUERY_SO_STATISTICS);
    const UINT Written = Capacity < 5 ? Capacity : 5;

    T.Gs(VertexStage(T, 9), OneBuffer, ARRAYSIZE(OneBuffer), &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->Begin(Query);
    T.Draw(9);
    T.Draw(6);
    T.Ctx->End(Query);
    Unbind(T);
    if (Predicate)
    {
        BOOL Overflow = 0x55;
        if (T.Data(Query, &Overflow, sizeof(Overflow)) && Overflow != (Capacity < 5))
            T.Fail("overflow predicate is %d, expected %d", Overflow, Capacity < 5);
    }
    else
    {
        D3D11_QUERY_DATA_SO_STATISTICS Data = {~0ULL, ~0ULL};
        if (T.Data(Query, &Data, sizeof(Data)) &&
            (Data.NumPrimitivesWritten != Written || Data.PrimitivesStorageNeeded != 5))
            T.Fail("SO_STATISTICS: written %I64u needed %I64u, expected %u and 5",
                   Data.NumPrimitivesWritten, Data.PrimitivesStorageNeeded, Written);
    }
}

static void Statistics(Test &T) { Counters(T, 5, false); }
static void StatisticsOverflow(Test &T) { Counters(T, 4, false); }
static void PredicateClear(Test &T) { Counters(T, 5, true); }
static void PredicateSet(Test &T) { Counters(T, 4, true); }

static void GsStatistics(Test &T)
{
    static const UINT Stride = 8, Offset = 0;
    D3D11_QUERY_DATA_SO_STATISTICS Data = {~0ULL, ~0ULL};
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, 1024);
    ID3D11Query *Query = T.Query(D3D11_QUERY_SO_STATISTICS);

    VertexStage(T, 6);
    T.Gs(T.Compile("gs_4_0", SoGs), TagEntry, 1, &Stride, 1);
    Bind(T, 1, &Buffer, &Offset);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return;
    T.Ctx->Begin(Query);
    T.Draw(6);
    T.Ctx->End(Query);
    Unbind(T);
    /* 1 + n % 3 triangles for n = 1..6. */
    if (T.Data(Query, &Data, sizeof(Data)) &&
        (Data.NumPrimitivesWritten != 12 || Data.PrimitivesStorageNeeded != 12))
        T.Fail("SO_STATISTICS: written %I64u needed %I64u, expected 12 and 12",
               Data.NumPrimitivesWritten, Data.PrimitivesStorageNeeded);
}

const Case StreamOutputCases[] =
{
    {"so_vs_points", SO, VsPoints, "one buffer, three partial elements, point list"},
    {"so_vs_line_strip", SO, VsLineStrip, "same, line strip written as lines"},
    {"so_vs_triangle_list", SO, VsTriangleList, "same, triangle list"},
    {"so_vs_triangle_strip", SO, VsTriangleStrip, "same, triangle strip written as triangles"},
    {"so_vs_stride", SO, VsStride, "stride with a gap, start offset"},
    {"so_vs_indexed_instanced", SO, VsIndexedInstanced, "indexed, instanced line strip"},
    {"so_append", SO, Append, "append to two buffers in turn, new explicit offset"},
    {"so_overflow", SO, Overflow, "no partial primitive when the buffer is full"},
    {"so_four_buffers", SO, FourPlain, "four buffers with 1 to 4 components"},
    {"so_four_offsets", SO, FourOffsets, "same with different start offsets"},
    {"so_four_overflow", SO, FourOverflow, "one full buffer stops all four"},
    {"so_draw_auto", SO | GATE_DRAW_AUTO, DrawAuto, "DrawAuto of a stream-output buffer"},
    {"so_draw_auto_append", SO | GATE_DRAW_AUTO, DrawAutoAppend, "same after an appended draw"},
    {"so_draw_auto_offset", SO | GATE_DRAW_AUTO, DrawAutoOffset, "same with a vertex buffer offset"},
    {"so_draw_auto_gs", SOGS, DrawAutoGs, "same into a geometry shader, also with an offset"},
    {"so_gs", SOGS, GsOnly, "geometry shader triangle strips, no rasterization"},
    {"so_gs_raster", SOGS, GsRaster, "same, also rasterized"},
    {"so_gs_no_buffer", SOGS, GsNoBuffer, "same, rasterized without a buffer"},
    {"so_gs_four_buffers", SOGS, GsFourBuffers, "geometry shader points into four buffers"},
    {"so_vs_raster", SOGS, VsRaster, "vertex shader stream output, also rasterized"},
    {"so_vs_raster_primitive_id", SOGS, VsRasterPrimitiveId, "same, SV_PrimitiveID in the pixel shader"},
    {"so_vs_raster_small_buffer", SOGS, VsRasterSmallBuffer, "same, no vertex fits into the buffer"},
    {"so_vs_reads_view", SO, VsReadsView, "the vertex shader writes values from a buffer view"},
    {"so_gs_mrt", SOGS, GsMrt, "geometry shader stream output and two color targets"},
    {"so_gs_layers", SOGS, GsLayers, "same, SV_RenderTargetArrayIndex"},
    {"so_gs_clip_distance", SOGS, GsClipDistance, "same, SV_ClipDistance"},
    {"so_gs_depth_only", SOGS, GsDepthOnly, "same, depth writes without a pixel shader"},
    {"so_gs_no_depth_test", SOGS, GsNoDepthTest, "same with the depth test off, so nothing is rasterized"},
    {"so_read_as_srv", SO, ReadBack, "vertex shader reads the written buffer"},
    {"so_statistics", SOGS | GATE_SO_STATS, Statistics, "SO_STATISTICS, all primitives fit"},
    {"so_statistics_overflow", SOGS | GATE_SO_STATS, StatisticsOverflow, "same, the last one does not"},
    {"so_statistics_gs", SOGS | GATE_SO_STATS, GsStatistics, "SO_STATISTICS of a geometry shader"},
    {"so_predicate_clear", SOGS | GATE_SO_STATS, PredicateClear, "SO_OVERFLOW_PREDICATE without overflow"},
    {"so_predicate_set", SOGS | GATE_SO_STATS, PredicateSet, "same with overflow"},
};
const UINT StreamOutputCaseCount = ARRAYSIZE(StreamOutputCases);
