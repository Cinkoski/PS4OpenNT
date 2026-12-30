/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Dynamic linkage: interfaces, class instances and their data
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * Each shader has one interface variable, so an element of the variable is also the slot
 * of its class instance. All lanes of a draw use the same index: Direct3D does not define
 * a call whose index differs between them.
 */
#include "test.h"

enum { VECTORS = 16, MAX_SLOTS = 8 };

/* The number behind the name of an instance is its first vector in b2 or b5. */
static const char *const Classes =
    "interface IPaint { float4 Get(); };\n"
    "class CFixed : IPaint { float4 Get() { return Color(1, 2, 3, 4); } };\n"
    "class CSum : IPaint { float4 a, b; float4 Get() { return (a + 2 * b) / 255; } };\n"
    "class CLoop : IPaint { float4 step; uint count; float4 Get() {\n"
    "  float4 c = 0; [loop] for (uint i = 0; i < count; ++i) c += step / 255; return c; } };\n"
    "class CImage : IPaint { float4 bias; Texture2D image; SamplerState s; Texture2D<uint4> more; float4 Get() {\n"
    "  return image.SampleLevel(s, float2(0.375, 0.5), 0) + (bias + more.Load(int3(1, 0, 0))) / 255; } };\n"
    "cbuffer B2 : register(b2) { float4 pad2[3]; CSum b2_3; CImage b2_5; CLoop b2_6; };\n"
    "cbuffer B5 : register(b5) { CSum b5_0[3]; float4 pad5[4]; CImage b5_10; };\n";

enum Kind { CONSTANT, SUM, LOOP, IMAGE };
static const char *const ClassNames[] = {"CFixed", "CSum", "CLoop", "CImage"};

struct Paint
{
    const char *Name;       /* NULL: only the application knows the instance. */
    UINT Index;
    Kind Class;
    UINT Buffer, Vector, Texture, Sampler;
};

static const Paint Paints[] =
{
    {"b2_3", 0, SUM, 2, 3, 0, 0},
    {"b5_0", 0, SUM, 5, 0, 0, 0},
    {"b5_0", 1, SUM, 5, 2, 0, 0},
    {"b5_0", 2, SUM, 5, 4, 0, 0},
    {"b2_5", 0, IMAGE, 2, 5, 0, 0},
    {"b5_10", 0, IMAGE, 5, 10, 2, 1},
    {NULL, 0, CONSTANT, 0, 0, 0, 0},    /* An instance without data has no name. */
    {"b2_6", 0, LOOP, 2, 6, 0, 0},
    {NULL, 0, SUM, 2, 9, 0, 0},
    {NULL, 0, SUM, 5, 14, 0, 0},
    {NULL, 0, IMAGE, 5, 1, 0, 1},
    {NULL, 0, IMAGE, 2, 12, 2, 0},
};

static UINT Constant(UINT Buffer, UINT Vector, UINT Component)
{
    return Vector + (Buffer == 5 ? 20 : 0) + Component * 10;
}

/* The left texel of the image in t0 or t2. The right one has 40 more in each byte. */
static UINT Texels(UINT Texture, UINT Component)
{
    return 15 + Texture * 12 + Component * 5;
}

/* Add what the class returns, in units of 1/255. */
static void Evaluate(const Paint &P, UINT *Sum)
{
    for (UINT i = 0; i < 4; ++i)
        switch (P.Class)
        {
            case CONSTANT:
                Sum[i] += i + 1;
                break;
            case SUM:
                Sum[i] += Constant(P.Buffer, P.Vector, i) + 2 * Constant(P.Buffer, P.Vector + 1, i);
                break;
            case LOOP:
                Sum[i] += 5 * (i + 1);
                break;
            case IMAGE:
                /* Point sampling reads the left texel, a linear filter adds a quarter of the difference. */
                Sum[i] += Texels(P.Texture, i) + (P.Sampler ? 10 : 0) + Constant(P.Buffer, P.Vector, i) + P.Texture + i;
                break;
        }
}

static UINT Pack(const UINT *Sum)
{
    UINT Result = 0;

    for (UINT i = 0; i < 4; ++i)
        Result |= (Sum[i] < 255 ? Sum[i] : 255) << i * 8;
    return Result;
}

static UINT Expected(const Paint &P)
{
    UINT Sum[4] = {};

    Evaluate(P, Sum);
    return Pack(Sum);
}

struct Resources
{
    ID3D11Buffer *Constants[6];
    ID3D11ShaderResourceView *Views[4]; /* image and more of b2_5, then of b5_10 */
    ID3D11SamplerState *Samplers[2];
};

static Resources Create(Test &T)
{
    Resources R = {};

    for (UINT b = 2; b <= 5; b += 3)
    {
        float Data[VECTORS][4];

        for (UINT i = 0; i < VECTORS * 4; ++i)
            Data[i / 4][i % 4] = (float)Constant(b, i / 4, i % 4);
        if (b == 2)
        {
            const UINT Count = 5;

            for (UINT i = 0; i < 4; ++i)
                Data[6][i] = (float)(i + 1);
            memcpy(Data[7], &Count, sizeof(Count));
        }
        R.Constants[b] = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Data, sizeof(Data));
    }
    for (UINT t = 0; t < 4; t += 2)
    {
        const UINT Image[2] = {PIXEL(Texels(t, 0), Texels(t, 1), Texels(t, 2), Texels(t, 3)),
                               PIXEL(Texels(t, 0) + 40, Texels(t, 1) + 40, Texels(t, 2) + 40, Texels(t, 3) + 40)};
        const UINT More[2] = {PIXEL(99, 99, 99, 99), PIXEL(t, t + 1, t + 2, t + 3)};

        R.Views[t] = T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1, 1, D3D11_BIND_SHADER_RESOURCE, Image, 8));
        R.Views[t + 1] = T.Srv(T.Texture(DXGI_FORMAT_R8G8B8A8_UINT, 2, 1, 1, D3D11_BIND_SHADER_RESOURCE, More, 8));
    }
    R.Samplers[0] = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_POINT);
    R.Samplers[1] = T.Sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR);
    return R;
}

static ID3D11ClassLinkage *Linkage(Test &T)
{
    ID3D11ClassLinkage *Result = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreateClassLinkage(&Result), "CreateClassLinkage"))
        return NULL;
    T.Own(Result);
    return Result;
}

static ID3D11ClassInstance *Instance(Test &T, ID3D11ClassLinkage *Library, const Paint &P)
{
    ID3D11ClassInstance *Result = NULL;
    HRESULT Hr;

    if (T.Bad())
        return NULL;
    Hr = P.Name ? Library->GetClassInstance(P.Name, P.Index, &Result) :
                  Library->CreateClassInstance(ClassNames[P.Class], P.Buffer, P.Vector, P.Texture, P.Sampler, &Result);
    if (!T.Check(Hr, P.Name ? "GetClassInstance" : "CreateClassInstance"))
        return NULL;
    T.Own(Result);
    return Result;
}

static ID3DBlob *Compile(Test &T, const char *Profile, const char *Tail)
{
    char *Text = (char *)T.Memory(strlen(Classes) + strlen(Tail) + 1);

    strcpy(Text, Classes);
    return T.Compile(Profile, strcat(Text, Tail));
}

static ID3D11PixelShader *Ps(Test &T, ID3D11ClassLinkage *Library, const char *Tail)
{
    ID3DBlob *Code = Compile(T, "ps_5_0", Tail);
    ID3D11PixelShader *Shader = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), Library, &Shader),
                            "CreatePixelShader"))
        return NULL;
    T.Own(Shader);
    return Shader;
}

/* A triangle that covers the viewport, and what the classes read. */
static void Setup(Test &T, UINT Width)
{
    const Resources R = Create(T);

    T.Targets(Width, 1);
    T.Vs("float4 main(uint i : SV_VertexID) : SV_Position {\n"
         "  return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.5, 1); }\n");
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    if (T.Bad())
        return;
    T.Ctx->PSSetConstantBuffers(0, 6, R.Constants);
    T.Ctx->PSSetShaderResources(0, 4, R.Views);
    T.Ctx->PSSetSamplers(0, 2, R.Samplers);
}

static void DrawPixel(Test &T, UINT x)
{
    T.Viewport((float)x, 0, 1, 1);
    T.Draw(3);
}

static void Functions(Test &T)
{
    /* No instance has data; the shader is bound again with each of its classes. */
    static const char *const Names[] = {"CFirst", "CSecond", "CThird"};
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11PixelShader *Shader;
    ID3D11ClassInstance *Slot[3];

    Setup(T, 6);
    Shader = Ps(T, Library,
        "class CFirst : IPaint { float4 Get() { return Color(10, 20, 30, 40); } };\n"
        "class CSecond : IPaint { float4 Get() { return Color(50, 60, 70, 80); } };\n"
        "class CThird : IPaint { float4 Get() { return Color(90, 100, 110, 120); } };\n"
        "IPaint paint;\n"
        "float4 main() : SV_Target { return paint.Get(); }\n");
    for (UINT i = 0; i < 3; ++i)
    {
        if (T.Bad() || !T.Check(Library->CreateClassInstance(Names[i], 0, 0, 0, 0, &Slot[i]), "CreateClassInstance"))
            return;
        T.Own(Slot[i]);
    }
    Pixels Image = T.Image();
    for (UINT x = 0; x < 6 && !T.Bad(); ++x)
    {
        const UINT i = x * 2 % 3, Base = 10 + i * 40;

        T.Ctx->PSSetShader(Shader, &Slot[i], 1);
        DrawPixel(T, x);
        Image.At(x, 0) = PIXEL(Base, Base + 10, Base + 20, Base + 30);
    }
    T.Expect(Image);
}

/* One draw with each instance of a class in the only slot. */
static void Single(Test &T, UINT Classes)
{
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11PixelShader *Shader;
    UINT x = 0;

    Setup(T, ARRAYSIZE(Paints));
    Shader = Ps(T, Library, "IPaint paint;\nfloat4 main() : SV_Target { return paint.Get(); }\n");
    Pixels Image = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(Paints) && !T.Bad(); ++i)
    {
        ID3D11ClassInstance *Slot = Classes >> Paints[i].Class & 1 ? Instance(T, Library, Paints[i]) : NULL;

        if (!Slot)
            continue;
        T.Ctx->PSSetShader(Shader, &Slot, 1);
        DrawPixel(T, x);
        Image.At(x++, 0) = Expected(Paints[i]);
    }
    T.Expect(Image);
}

static void Members(Test &T) { Single(T, 1 << SUM | 1 << LOOP); }
static void Images(Test &T) { Single(T, 1 << IMAGE); }
static void Mixed(Test &T) { Single(T, ~0U); }

/* Eight instances of all classes; the shader adds up a range of them. */
static void Range(Test &T, const char *Tail)
{
    static const BYTE Sets[2][MAX_SLOTS] = {{0, 1, 2, 3, 4, 5, 6, 7}, {10, 6, 1, 9, 11, 8, 5, 0}};
    static const BYTE Ranges[][2] = {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 1}, {6, 2}, {0, 0}};
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11PixelShader *Shader;

    Setup(T, 2 * ARRAYSIZE(Ranges));
    Shader = Ps(T, Library, Tail);
    Pixels Image = T.Image();
    for (UINT s = 0; s < 2 && !T.Bad(); ++s)
    {
        ID3D11ClassInstance *Slots[MAX_SLOTS];

        for (UINT i = 0; i < MAX_SLOTS; ++i)
            Slots[i] = Instance(T, Library, Paints[Sets[s][i]]);
        if (T.Bad())
            return;
        T.Ctx->PSSetShader(Shader, Slots, MAX_SLOTS);
        for (UINT r = 0; r < ARRAYSIZE(Ranges) && !T.Bad(); ++r)
        {
            const UINT x = s * ARRAYSIZE(Ranges) + r, Values[4] = {Ranges[r][0], Ranges[r][1]};
            ID3D11Buffer *Constants = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Values, sizeof(Values));
            UINT Sum[4] = {};

            if (T.Bad())
                return;
            T.Ctx->PSSetConstantBuffers(0, 1, &Constants);
            DrawPixel(T, x);
            for (UINT i = 0; i < Values[1]; ++i)
                Evaluate(Paints[Sets[s][Values[0] + i]], Sum);
            Image.At(x, 0) = Pack(Sum);
        }
    }
    T.Expect(Image);
}

static void Indexed(Test &T)
{
    Range(T,
        "cbuffer B0 : register(b0) { uint first, count; };\n"
        "IPaint paint[8];\n"
        "float4 main() : SV_Target {\n"
        "  float4 c = 0;\n"
        "  [loop] for (uint i = 0; i < count; ++i) c += paint[first + i].Get();\n"
        "  return c; }\n");
}

/* FXC moves parts of the called functions in front of a call with a constant index. */
static void Branches(Test &T)
{
    Range(T,
        "cbuffer B0 : register(b0) { uint first, count; };\n"
        "IPaint paint[8];\n"
        "float4 main() : SV_Target {\n"
        "  float4 c = 0;\n"
        "  if (count == 0) return c;\n"
        "  if (first == 0) c = paint[0].Get(); else if (first == 5) c = paint[5].Get();\n"
        "  else c = paint[first].Get();\n"
        "  if (count == 2) c += paint[7].Get();\n"
        "  return c; }\n");
}

static void VertexShader(Test &T)
{
    /* With a vertex buffer, so that the shader is compiled for the input layout. */
    const Resources R = Create(T);
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3DBlob *Code = Compile(T, "vs_5_0",
        "IPaint paint;\n"
        "GO main(uint id : ID) { GO o; o.p = Center(id, 0); o.c = paint.Get(); return o; }\n");
    ID3D11VertexShader *Shader = NULL;
    UINT Ids[ARRAYSIZE(Paints)];

    for (UINT i = 0; i < ARRAYSIZE(Ids); ++i)
        Ids[i] = i;
    T.Targets(ARRAYSIZE(Paints), 1);
    T.Ids(Code, Ids, ARRAYSIZE(Ids));
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad() || !T.Check(T.Dev->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), Library, &Shader),
                            "CreateVertexShader"))
        return;
    T.Own(Shader);
    T.Ctx->VSSetConstantBuffers(0, 6, R.Constants);
    T.Ctx->VSSetShaderResources(0, 4, R.Views);
    T.Ctx->VSSetSamplers(0, 2, R.Samplers);
    Pixels Image = T.Image();
    for (UINT i = 0; i < ARRAYSIZE(Paints) && !T.Bad(); ++i)
    {
        ID3D11ClassInstance *Slot = Instance(T, Library, Paints[i]);

        if (T.Bad())
            return;
        T.Ctx->VSSetShader(Shader, &Slot, 1);
        T.Draw(1, i);
        Image.At(i, 0) = Expected(Paints[i]);
    }
    T.Expect(Image);
}

static void ComputeShader(Test &T)
{
    /* The group ID indexes the instances: all lanes of a group agree. */
    static const BYTE Set[MAX_SLOTS] = {11, 0, 7, 5, 6, 9, 4, 3};
    const Resources R = Create(T);
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3DBlob *Code = Compile(T, "cs_5_0",
        "IPaint paint[8];\n"
        "RWStructuredBuffer<uint4> result : register(u0);\n"
        "[numthreads(1, 1, 1)] void main(uint g : SV_GroupID) {\n"
        "  result[g] = (uint4)(paint[g].Get() * 255 + 0.5); }\n");
    ID3D11Buffer *Output = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, MAX_SLOTS * 16,
                                          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    ID3D11ClassInstance *Slots[MAX_SLOTS];
    ID3D11ComputeShader *Shader = NULL;
    UINT Sums[MAX_SLOTS][4] = {};

    T.CsUav(0, T.Uav(Output));
    if (T.Bad() || !T.Check(T.Dev->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), Library, &Shader),
                            "CreateComputeShader"))
        return;
    T.Own(Shader);
    for (UINT i = 0; i < MAX_SLOTS; ++i)
    {
        Slots[i] = Instance(T, Library, Paints[Set[i]]);
        Evaluate(Paints[Set[i]], Sums[i]);
    }
    if (T.Bad())
        return;
    T.Ctx->CSSetConstantBuffers(0, 6, R.Constants);
    T.Ctx->CSSetShaderResources(0, 4, R.Views);
    T.Ctx->CSSetSamplers(0, 2, R.Samplers);
    T.Ctx->CSSetShader(Shader, Slots, MAX_SLOTS);
    T.Dispatch(MAX_SLOTS);
    T.ExpectWords("result", Output, Sums[0], MAX_SLOTS * 4);
}

const Case LinkageCases[] =
{
    {"linkage_functions", GATE_FL11, Functions, "classes without data in one interface, bound in turn"},
    {"linkage_members", GATE_FL11, Members, "member variables in b2 and b5, instances of the shader and the application"},
    {"linkage_images", GATE_FL11, Images, "texture and sampler members at different first slots"},
    {"linkage_mixed", GATE_FL11, Mixed, "all these classes in turn in one interface"},
    {"linkage_indexed", GATE_FL11, Indexed, "an index from a constant buffer selects one of 8 instances, in a loop"},
    {"linkage_branches", GATE_FL11, Branches, "same, mixed with constant indices in branches"},
    {"linkage_vs", GATE_FL11, VertexShader, "all these classes in a vertex shader with an input layout"},
    {"linkage_cs", GATE_FL11 | GATE_COMPUTE, ComputeShader, "8 instances indexed by SV_GroupID"},
};
const UINT LinkageCaseCount = ARRAYSIZE(LinkageCases);
