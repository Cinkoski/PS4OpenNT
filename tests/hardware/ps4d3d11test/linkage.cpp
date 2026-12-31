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
 *
 * The shaders are compiled ahead of time from linkage.hlsl, because the compiler of the
 * console has no interfaces.
 */
#include "test.h"
#include "linkage_instances.h"
#include "linkage_shaders.h"

enum { VECTORS = 16 };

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

/* Like T.Check(). Without support for interfaces the runtime of LiberNT refuses the shader or
 * the instance itself, and the driver never sees them: that is not a failure of the driver. */
static bool Linked(Test &T, ID3D11ClassLinkage *Library, HRESULT Hr, const char *What)
{
    ID3D11ClassInstance *Probe = NULL;

    if (Hr != E_NOTIMPL)
        return T.Check(Hr, What);
    /* A runtime with class linkage knows no such instance, but it knows the method. */
    if (Library->GetClassInstance("", 0, &Probe) == E_NOTIMPL)
        T.Skip("the Direct3D runtime, not the driver, has no class linkage: %s returned E_NOTIMPL", What);
    else
        T.Check(Hr, What);
    if (Probe)
        Probe->Release();
    return false;
}

static ID3D11ClassInstance *Instance(Test &T, ID3D11ClassLinkage *Library, const Paint &P)
{
    ID3D11ClassInstance *Result = NULL;
    char What[64];
    HRESULT Hr;

    if (T.Bad())
        return NULL;
    if (P.Name)
    {
        sprintf(What, "GetClassInstance(%s[%u])", P.Name, P.Index);
        Hr = Library->GetClassInstance(P.Name, P.Index, &Result);
    }
    else
    {
        sprintf(What, "CreateClassInstance(%s, b%u, %u, t%u, s%u)", ClassNames[P.Class], P.Buffer, P.Vector,
                P.Texture, P.Sampler);
        Hr = Library->CreateClassInstance(ClassNames[P.Class], P.Buffer, P.Vector, P.Texture, P.Sampler, &Result);
    }
    if (!Linked(T, Library, Hr, What))
        return NULL;
    T.Own(Result);
    return Result;
}

/* The arguments of Ps() for an array of linkage_shaders.h */
#define PIXEL_SHADER(Array) Array, sizeof(Array), "CreatePixelShader(" #Array ")"

static ID3D11PixelShader *Ps(Test &T, ID3D11ClassLinkage *Library, const void *Code, SIZE_T Bytes, const char *What)
{
    ID3D11PixelShader *Shader = NULL;

    if (T.Bad() || !Linked(T, Library, T.Dev->CreatePixelShader(Code, Bytes, Library, &Shader), What))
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
    Shader = Ps(T, Library, PIXEL_SHADER(LinkageFunctionsPs));
    for (UINT i = 0; i < 3; ++i)
    {
        if (T.Bad() || !Linked(T, Library, Library->CreateClassInstance(Names[i], 0, 0, 0, 0, &Slot[i]),
                                      Names[i]))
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
    Shader = Ps(T, Library, PIXEL_SHADER(LinkageSinglePs));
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
static void Range(Test &T, const void *Code, SIZE_T Bytes, const char *What)
{
    static const BYTE Ranges[][2] = {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 1}, {6, 2}, {0, 0}};
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11PixelShader *Shader;

    Setup(T, 2 * ARRAYSIZE(Ranges));
    Shader = Ps(T, Library, Code, Bytes, What);
    Pixels Image = T.Image();
    for (UINT s = 0; s < 2 && !T.Bad(); ++s)
    {
        ID3D11ClassInstance *Slots[MAX_SLOTS];

        for (UINT i = 0; i < MAX_SLOTS; ++i)
            Slots[i] = Instance(T, Library, Paints[PaintSets[s][i]]);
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
                Evaluate(Paints[PaintSets[s][Values[0] + i]], Sum);
            Image.At(x, 0) = Pack(Sum);
        }
    }
    T.Expect(Image);
}

static void Indexed(Test &T)
{
    Range(T, PIXEL_SHADER(LinkageIndexedPs));
}

/* FXC moves parts of the called functions in front of a call with a constant index. */
static void Branches(Test &T)
{
    Range(T, PIXEL_SHADER(LinkageBranchesPs));
}

static void VertexShader(Test &T)
{
    /* With a vertex buffer, so that the shader is compiled for the input layout. */
    const Resources R = Create(T);
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11VertexShader *Shader = NULL;
    UINT Ids[ARRAYSIZE(Paints)];

    for (UINT i = 0; i < ARRAYSIZE(Ids); ++i)
        Ids[i] = i;
    T.Targets(ARRAYSIZE(Paints), 1);    /* linkage.hlsl has this width. */
    static const D3D11_INPUT_ELEMENT_DESC Element =
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    const UINT Stride = sizeof(UINT), Offset = 0;
    ID3D11Buffer *Vertices = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Ids, sizeof(Ids));
    ID3D11InputLayout *Layout = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreateInputLayout(&Element, 1, LinkageVertexVs, sizeof(LinkageVertexVs), &Layout),
                            "CreateInputLayout"))
        return;
    T.Own(Layout);
    T.Ctx->IASetInputLayout(Layout);
    T.Ctx->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad() || !Linked(T, Library, T.Dev->CreateVertexShader(LinkageVertexVs, sizeof(LinkageVertexVs), Library,
                                                                  &Shader), "CreateVertexShader(LinkageVertexVs)"))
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
    const Resources R = Create(T);
    ID3D11ClassLinkage *Library = Linkage(T);
    ID3D11Buffer *Output = T.FilledBuffer(D3D11_BIND_UNORDERED_ACCESS, MAX_SLOTS * 16,
                                          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 16);
    ID3D11ClassInstance *Slots[MAX_SLOTS];
    ID3D11ComputeShader *Shader = NULL;
    UINT Sums[MAX_SLOTS][4] = {};

    T.CsUav(0, T.Uav(Output));
    if (T.Bad() || !Linked(T, Library, T.Dev->CreateComputeShader(LinkageComputeCs, sizeof(LinkageComputeCs), Library,
                                                                   &Shader), "CreateComputeShader(LinkageComputeCs)"))
        return;
    T.Own(Shader);
    for (UINT i = 0; i < MAX_SLOTS; ++i)
    {
        Slots[i] = Instance(T, Library, Paints[ComputeSet[i]]);
        Evaluate(Paints[ComputeSet[i]], Sums[i]);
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
