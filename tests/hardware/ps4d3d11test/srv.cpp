/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shader resource slots 0..127 of VS, GS and PS; dynamic linkage
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The driver keeps slots 16..127 in a separate table and uses it only for
 * shaders with more than 16 views or for conflicts between stages. The _all
 * cases therefore read every slot in one shader.
 */
#include "test.h"

static const UINT EdgeSlots[] = {0, 15, 16, 127};

enum Stage { STAGE_VS, STAGE_GS, STAGE_PS };

/* An 8x4 texture; only texel (5, 2) has the expected color. */
static ID3D11ShaderResourceView *Texel(Test &T, UINT Color)
{
    UINT Texels[8 * 4];

    for (UINT i = 0; i < ARRAYSIZE(Texels); ++i)
        Texels[i] = PIXEL(251, 252, 253, 254);
    Texels[2 * 8 + 5] = Color;
    return T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 8, 4, 1, D3D11_BIND_SHADER_RESOURCE, Texels, 32));
}

static void Set(Test &T, Stage Stage, UINT Slot, ID3D11ShaderResourceView *View)
{
    if (T.Bad())
        return;
    if (Stage == STAGE_VS)
        T.Ctx->VSSetShaderResources(Slot, 1, &View);
    else if (Stage == STAGE_GS)
        T.Ctx->GSSetShaderResources(Slot, 1, &View);
    else
        T.Ctx->PSSetShaderResources(Slot, 1, &View);
}

static UINT SlotColor(UINT Slot, UINT Tag)
{
    return PIXEL(Slot, 255 - Slot, Tag, 255);
}

/* "Fetch(n)" returns texel (5, 2) of the texture in slot n, for listed slots. */
static char *FetchSource(Test &T, const UINT *Slots, UINT Count, const char *Tail)
{
    char *Text = (char *)T.Memory(Count * 160 + strlen(Tail) + 256), *Out = Text;

    for (UINT i = 0; i < Count; ++i)
        Out += sprintf(Out, "Texture2D t%u : register(t%u);\n", Slots[i], Slots[i]);
    Out += sprintf(Out, "float4 Fetch(uint n) {\n  float4 c = 0;\n");
    for (UINT i = 0; i < Count; ++i)
        Out += sprintf(Out, "  c += n == %u ? t%u.Load(int3(5, 2, 0)) : 0;\n", Slots[i], Slots[i]);
    sprintf(Out, "  return c;\n}\n%s", Tail);
    return Text;
}

static const char PointVs[] = "struct VO { uint id : ID; };\n"
    "VO main(uint i : SV_VertexID) { VO o; o.id = i; return o; }\n";

/* Pixel x of row 0 shows slot x, fetched in the given stage. */
static void SlotShaders(Test &T, Stage Stage, const UINT *Slots, UINT Count)
{
    if (Stage == STAGE_VS)
    {
        T.Vs(FetchSource(T, Slots, Count,
             "GO main(uint i : SV_VertexID) { GO o; o.p = Center(i, 0); o.c = Fetch(i); return o; }\n"));
        T.Ps(PsColor);
    }
    else if (Stage == STAGE_GS)
    {
        T.Vs(PointVs);
        T.Gs(FetchSource(T, Slots, Count,
             "struct VO { uint id : ID; };\n"
             "[maxvertexcount(1)]\n"
             "void main(point VO v[1], inout PointStream<GO> s) {\n"
             "  GO o; o.p = Center(v[0].id, 0); o.c = Fetch(v[0].id); s.Append(o); }\n"));
        T.Ps(PsColor);
    }
    else
    {
        T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return Center(i, 0); }\n");
        T.Ps(FetchSource(T, Slots, Count,
             "float4 main(float4 p : SV_Position) : SV_Target { return Fetch((uint)p.x); }\n"));
    }
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
}

/* Slots without a resource must read as zero. */
static void Slots(Test &T, Stage Stage, bool All, bool Holes)
{
    UINT List[128], Count = All ? 128 : ARRAYSIZE(EdgeSlots);

    for (UINT i = 0; i < Count; ++i)
        List[i] = All ? i : EdgeSlots[i];
    T.Targets(128, 1);
    SlotShaders(T, Stage, List, Count);
    Pixels Expected = T.Image(0);
    for (UINT i = 0; i < Count; ++i)
    {
        /* 0 and 127 stay bound; 15 and 16 are holes, as is every third slot. */
        if (Holes && (List[i] == 15 || List[i] == 16 || (All && List[i] % 3 == 2)))
            continue;
        Expected.At(List[i], 0) = SlotColor(List[i], 77);
        Set(T, Stage, List[i], Texel(T, SlotColor(List[i], 77)));
    }
    T.Draw(128);
    T.Expect(Expected);
}

static void PsEdge(Test &T) { Slots(T, STAGE_PS, false, false); }
static void VsEdge(Test &T) { Slots(T, STAGE_VS, false, false); }
static void GsEdge(Test &T) { Slots(T, STAGE_GS, false, false); }
static void PsAll(Test &T) { Slots(T, STAGE_PS, true, false); }
static void VsAll(Test &T) { Slots(T, STAGE_VS, true, false); }
static void GsAll(Test &T) { Slots(T, STAGE_GS, true, false); }
static void PsHoles(Test &T) { Slots(T, STAGE_PS, true, true); }
static void VsHoles(Test &T) { Slots(T, STAGE_VS, true, true); }
static void GsHoles(Test &T) { Slots(T, STAGE_GS, true, true); }
static void EdgeHoles(Test &T)
{
    Slots(T, STAGE_PS, false, true);
}

/* --------------------------------------------- same slots in all stages -- */

/* Every stage reads the same four slots but has its own resources. Rows 0, 1
 * and 2 show what VS, GS and PS read; column x is EdgeSlots[x]. */
static void Stages(Test &T, bool WithGs, bool SameSlotsSharedView)
{
    T.Targets(4, 3);
    char *Vs = FetchSource(T, EdgeSlots, 4,
        "static const uint Edge[4] = {0, 15, 16, 127};\n"
        "struct VO { float4 p : SV_Position; float4 v : VS_DATA; uint i : INDEX; };\n"
        "VO main(uint i : SV_VertexID) { VO o; uint x = i % 4;\n"
        "  o.p = Center(x, i / 4); o.v = Fetch(x == 0 ? 0 : x == 1 ? 15 : x == 2 ? 16 : 127); o.i = i; return o; }\n");
    char *Gs = FetchSource(T, EdgeSlots, 4,
        "struct VO { float4 p : SV_Position; float4 v : VS_DATA; uint i : INDEX; };\n"
        "struct PI { float4 p : SV_Position; float4 v : VS_DATA; float4 g : GS_DATA; };\n"
        "[maxvertexcount(1)]\n"
        "void main(point VO v[1], inout PointStream<PI> s) { PI o; uint x = v[0].i % 4;\n"
        "  o.p = v[0].p; o.v = v[0].v; o.g = Fetch(x == 0 ? 0 : x == 1 ? 15 : x == 2 ? 16 : 127); s.Append(o); }\n");
    char *Ps = FetchSource(T, EdgeSlots, 4, WithGs ?
        "float4 main(float4 p : SV_Position, float4 v : VS_DATA, float4 g : GS_DATA) : SV_Target {\n"
        "  uint x = (uint)p.x, y = (uint)p.y;\n"
        "  float4 c = Fetch(x == 0 ? 0 : x == 1 ? 15 : x == 2 ? 16 : 127);\n"
        "  return y == 0 ? v : y == 1 ? g : c; }\n" :
        "float4 main(float4 p : SV_Position, float4 v : VS_DATA) : SV_Target {\n"
        "  uint x = (uint)p.x, y = (uint)p.y;\n"
        "  float4 c = Fetch(x == 0 ? 0 : x == 1 ? 15 : x == 2 ? 16 : 127);\n"
        "  return y == 0 ? v : c; }\n");
    T.Vs(Vs);
    if (WithGs)
        T.Gs(Gs);
    T.Ps(Ps);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);

    Pixels Expected = T.Image();
    for (UINT x = 0; x < 4; ++x)
    {
        UINT Colors[3];
        ID3D11ShaderResourceView *Views[3];

        for (UINT s = 0; s < 3; ++s)
        {
            /* Slot 16 may use one view in all stages. */
            const bool Shared = SameSlotsSharedView && x == 2 && s > 0;
            Colors[s] = Shared ? Colors[0] : SlotColor(EdgeSlots[x], 10 + s);
            Views[s] = Shared ? Views[0] : Texel(T, Colors[s]);
            Set(T, (Stage)s, EdgeSlots[x], Views[s]);
        }
        Expected.At(x, 0) = Colors[STAGE_VS];
        Expected.At(x, 1) = Colors[WithGs ? STAGE_GS : STAGE_PS];
        Expected.At(x, 2) = Colors[STAGE_PS];
    }
    T.Draw(12);
    T.Expect(Expected);
}

static void VsPs(Test &T) { Stages(T, false, false); }
static void VsGsPs(Test &T) { Stages(T, true, false); }
static void SharedView(Test &T) { Stages(T, true, true); }

static void AllStagesAllSlots(Test &T)
{
    /* 384 different textures in one draw: three full tables. */
    UINT List[128];

    for (UINT i = 0; i < 128; ++i)
        List[i] = i;
    T.Targets(128, 3);
    T.Vs(FetchSource(T, List, 128,
         "struct VO { float4 p : SV_Position; float4 v : VS_DATA; uint i : INDEX; };\n"
         "VO main(uint i : SV_VertexID) {\n"
         "  VO o; o.p = Center(i % 128, i / 128); o.v = Fetch(i % 128); o.i = i; return o; }\n"));
    T.Gs(FetchSource(T, List, 128,
         "struct VO { float4 p : SV_Position; float4 v : VS_DATA; uint i : INDEX; };\n"
         "struct PI { float4 p : SV_Position; float4 v : VS_DATA; float4 g : GS_DATA; };\n"
         "[maxvertexcount(1)]\n"
         "void main(point VO v[1], inout PointStream<PI> s) {\n"
         "  PI o; o.p = v[0].p; o.v = v[0].v; o.g = Fetch(v[0].i % 128); s.Append(o); }\n"));
    T.Ps(FetchSource(T, List, 128,
         "float4 main(float4 p : SV_Position, float4 v : VS_DATA, float4 g : GS_DATA) : SV_Target {\n"
         "  float4 c = Fetch((uint)p.x); uint y = (uint)p.y; return y == 0 ? v : y == 1 ? g : c; }\n"));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    Pixels Expected = T.Image();
    for (UINT s = 0; s < 3; ++s)
        for (UINT i = 0; i < 128; ++i)
        {
            Expected.At(i, s) = SlotColor(i, 30 + s);
            Set(T, (Stage)s, i, Texel(T, SlotColor(i, 30 + s)));
        }
    T.Draw(384);
    T.Expect(Expected);
}

/* ------------------------------------------------- null views, rebinding -- */

static void NullViews(Test &T, Stage Stage)
{
    /* Nothing is bound: load, sample, typed buffer and size all return zero. */
    static const char Body[] =
        "Texture2D a : register(t0); Texture2D b : register(t15); Texture2DArray c : register(t16);\n"
        "Buffer<uint4> d : register(t127); SamplerState s : register(s0);\n"
        "float4 Read(uint n) {\n"
        "  uint w, h, m; a.GetDimensions(0, w, h, m);\n"
        "  float4 r = 9;\n"
        "  if (n == 0) r = a.Load(int3(0, 0, 0));\n"
        "  if (n == 1) r = b.SampleLevel(s, float2(0.5, 0.5), 0);\n"
        "  if (n == 2) r = c.Load(int4(0, 0, 0, 0));\n"
        "  if (n == 3) r = d.Load(0);\n"
        "  if (n == 4) r = float4(w, h, m, 0);\n"
        "  return r + float4(n + 1, 0, 0, 0) / 255.0; }\n";
    char *Text = (char *)T.Memory(sizeof(Body) + 512);
    static const char *const Tails[] =
    {
        "GO main(uint i : SV_VertexID) { GO o; o.p = Center(i, 0); o.c = Read(i); return o; }\n",
        "struct VO { uint id : ID; };\n"
        "[maxvertexcount(1)]\n"
        "void main(point VO v[1], inout PointStream<GO> s) {\n"
        "  GO o; o.p = Center(v[0].id, 0); o.c = Read(v[0].id); s.Append(o); }\n",
        "float4 main(float4 p : SV_Position) : SV_Target { return Read((uint)p.x); }\n",
    };

    sprintf(Text, "%s%s", Body, Tails[Stage]);
    T.Targets(5, 1);
    if (Stage == STAGE_VS)
        T.Vs(Text);
    else if (Stage == STAGE_GS)
    {
        T.Vs(PointVs);
        T.Gs(Text);
    }
    else
        T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return Center(i, 0); }\n");
    T.Ps(Stage == STAGE_PS ? Text : PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(5);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 5; ++i)
        Expected.At(i, 0) = i + 1;
    T.Expect(Expected);
}

static void PsNull(Test &T) { NullViews(T, STAGE_PS); }
static void VsNull(Test &T) { NullViews(T, STAGE_VS); }
static void GsNull(Test &T) { NullViews(T, STAGE_GS); }

static void Rebind(Test &T)
{
    /* Between draws only the view in slot 127 changes; it ends up unbound. */
    UINT List[128];

    for (UINT i = 0; i < 128; ++i)
        List[i] = i;
    T.Targets(128, 4);
    T.Vs("cbuffer Row : register(b0) { uint row; };\n"
         "float4 main(uint i : SV_VertexID) : SV_Position { return Center(i, row); }\n");
    T.Ps(FetchSource(T, List, 128, "float4 main(float4 p : SV_Position) : SV_Target { return Fetch((uint)p.x); }\n"));
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    for (UINT i = 0; i < 127; ++i)
        Set(T, STAGE_PS, i, Texel(T, SlotColor(i, 1)));
    Pixels Expected = T.Image();
    for (UINT Row = 0; Row < 4 && !T.Bad(); ++Row)
    {
        const UINT Values[4] = {Row, 0, 0, 0};
        ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
        if (T.Bad())
            return;
        T.Ctx->VSSetConstantBuffers(0, 1, &Constants);
        Set(T, STAGE_PS, 127, Row == 3 ? NULL : Texel(T, PIXEL(200 + Row, 1, 2, 3)));
        T.Draw(128);
        for (UINT i = 0; i < 127; ++i)
            Expected.At(i, Row) = SlotColor(i, 1);
        Expected.At(127, Row) = Row == 3 ? 0 : PIXEL(200 + Row, 1, 2, 3);
    }
    T.Expect(Expected);
}

static void Kinds(Test &T)
{
    /* Buffer, array slice and sampled texture in the high slots. */
    UINT Elements[4 * 4], Slices[4 * 4 * 3], Texels[2 * 1] = {PIXEL(10, 20, 30, 40), PIXEL(20, 40, 60, 80)};

    for (UINT i = 0; i < ARRAYSIZE(Elements); ++i)
        Elements[i] = 100 + i;
    for (UINT i = 0; i < ARRAYSIZE(Slices); ++i)
        Slices[i] = PIXEL(i, 2, 3, 4);
    T.Targets(8, 1);
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position { return Center(i, 0); }\n");
    T.Ps("Buffer<uint4> b : register(t127); Texture2DArray a : register(t16); Texture2D t : register(t100);\n"
         "SamplerState s : register(s15);\n"
         "float4 main(float4 p : SV_Position) : SV_Target {\n"
         "  uint x = (uint)p.x;\n"
         "  if (x < 4) return b.Load(x) / 255.0;\n"
         "  if (x < 7) return a.Load(int4(x - 4, 3, x - 4, 0));\n"
         "  return t.SampleLevel(s, float2(0.5, 0.5), 0); }\n");
    Set(T, STAGE_PS, 127, T.BufferSrv(Elements, sizeof(Elements), DXGI_FORMAT_R32G32B32A32_UINT, 4));
    Set(T, STAGE_PS, 16, T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4, 3, D3D11_BIND_SHADER_RESOURCE, Slices, 16)));
    Set(T, STAGE_PS, 100, T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, D3D11_BIND_SHADER_RESOURCE, Texels, 8)));
    ID3D11SamplerState *Linear = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR);
    if (T.Bad())
        return;
    T.Ctx->PSSetSamplers(15, 1, &Linear);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    T.Draw(8);
    Pixels Expected = T.Image();
    for (UINT i = 0; i < 4; ++i)
        Expected.At(i, 0) = PIXEL(100 + i * 4, 101 + i * 4, 102 + i * 4, 103 + i * 4);
    for (UINT i = 0; i < 3; ++i)
        Expected.At(4 + i, 0) = Slices[i * 16 + 12 + i];
    Expected.At(7, 0) = PIXEL(15, 30, 45, 60);
    T.Expect(Expected);
}

static void DynamicLinkage(Test &T)
{
    T.Skip("needs shader model 5 and feature level 11_0, which the driver does not report");
}

const Case SrvCases[] =
{
    {"srv_ps_edge", 0, PsEdge, "PS reads slots 0, 15, 16, 127"},
    {"srv_vs_edge", 0, VsEdge, "VS reads slots 0, 15, 16, 127"},
    {"srv_gs_edge", GS, GsEdge, "GS reads slots 0, 15, 16, 127"},
    {"srv_ps_edge_holes", 0, EdgeHoles, "same in PS, slots 15 and 16 unbound"},
    {"srv_ps_all", GATE_SRV_EXT, PsAll, "PS reads all 128 slots"},
    {"srv_vs_all", GATE_SRV_EXT, VsAll, "VS reads all 128 slots"},
    {"srv_gs_all", GS | GATE_SRV_EXT, GsAll, "GS reads all 128 slots"},
    {"srv_ps_all_holes", GATE_SRV_EXT, PsHoles, "same in PS, every third slot unbound"},
    {"srv_vs_all_holes", GATE_SRV_EXT, VsHoles, "same in VS"},
    {"srv_gs_all_holes", GS | GATE_SRV_EXT, GsHoles, "same in GS"},
    {"srv_vs_ps", GATE_SRV_EXT, VsPs, "same slots, different resources in VS and PS"},
    {"srv_vs_gs_ps", GS | GATE_SRV_EXT, VsGsPs, "same slots, different resources in VS, GS and PS"},
    {"srv_shared_view", GS | GATE_SRV_EXT, SharedView, "same, but one view shared by all stages"},
    {"srv_vs_gs_ps_all", GS | GATE_SRV_EXT, AllStagesAllSlots, "384 textures, 128 for each stage"},
    {"srv_ps_null", 0, PsNull, "PS reads unbound textures and buffers as zero"},
    {"srv_vs_null", 0, VsNull, "same in VS"},
    {"srv_gs_null", GS, GsNull, "same in GS"},
    {"srv_rebind", GATE_SRV_EXT, Rebind, "only the view in slot 127 changes between draws"},
    {"srv_kinds", 0, Kinds, "buffer, array and sampled texture in high slots"},
    {"dynamic_linkage", 0, DynamicLinkage, "always skipped: needs shader model 5"},
};
const UINT SrvCaseCount = ARRAYSIZE(SrvCases);
