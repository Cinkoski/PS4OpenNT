/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared harness of the self-checking cases
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ARRAYSIZE
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

/* Every byte that no draw may touch keeps this value. */
#define FILL 0xfeedfaceU
/* Clear color of all color targets, R8G8B8A8. */
#define CLEAR 0x40404040U
#define PIXEL(r, g, b, a) \
    ((UINT)(r) | ((UINT)(g) << 8) | ((UINT)(b) << 16) | ((UINT)(a) << 24))

/* The driver keeps these paths closed until a boot probe passes; see gates.cpp. */
enum
{
    GATE_POINT_GS = 1 << 0,
    GATE_GEOMETRY_GS = 1 << 1,
    GATE_SO = 1 << 2,
    GATE_SO_SLOTS = 1 << 3,
    GATE_DRAW_AUTO = 1 << 4,
    GATE_GS_SO = 1 << 5,
    GATE_SO_STATS = 1 << 6,
    GATE_SRV_EXT = 1 << 7,
    GATE_TESS = 1 << 8,
    GATE_FL11 = 1 << 9,         /* the driver may report feature level 11_0 */
    GATE_TESS_GS = 1 << 10,     /* geometry shader and stream output behind patches */
    GATE_PREDICATE = 1 << 11,   /* occlusion predicates */
    GATE_PS_UAV = 1 << 12,      /* pixel-shader UAVs */
    GATE_COMPUTE = 1 << 13,     /* dispatches; the driver tests them at every start */
    GATE_MSAA = 1 << 14,        /* color targets with 4 and 8 samples */
    GATE_MSAA_DEPTH = 1 << 15,
    GATE_STATISTICS = 1 << 16,  /* pipeline statistics that the GPU counts */
    GATE_SCRATCH = 1 << 17,     /* shaders that need more registers than the GPU has */
    GATE_MSAA_FORMATS = 1 << 18, /* the color formats that only GfxMsaaFormatsProbe covers */
    GATE_TEXTURE_FORMATS = 1 << 19, /* textures of R32G32B32, R8G8_B8G8 and G8R8_G8B8 */
    GATE_MSAA_OPAQUE = 1 << 20, /* B5G6R5 and B8G8R8X8 with samples */
    GATE_DEPTH_MIPS = 1 << 21,  /* one view of several depth levels */
    GATE_MIN_LOD = 1 << 22,     /* SetResourceMinLOD; not a part of -gates on */
    GATE_MSAA_TARGETS = 1 << 23, /* several targets with samples, layers and views of slices */
    GATE_COUNT = 24,
    GATE_ALL = (1 << GATE_COUNT) - 1,

    /* Not a gate: the case takes the GPU paths that a process has to ask for. */
    OPT_IN = 1 << 30,

    /* Sets of gates that the driver checks together. */
    GS = GATE_POINT_GS | GATE_GEOMETRY_GS,
    SO = GATE_SO | GATE_SO_SLOTS,
    SOGS = GS | SO | GATE_GS_SO,
};

class Test;

struct Case
{
    const char *Name;
    UINT Gates;
    void (*Run)(Test &);
    const char *What;
};

extern const Case GeometryCases[], StreamOutputCases[], SrvCases[], TessellationCases[], ComputeCases[],
                  FeatureLevelCases[], LimitCases[], MsaaCases[], QueryCases[], FormatCases[], FormatUavCases[],
                  MipCases[], OmUavCases[], LinkageCases[];
extern const UINT GeometryCaseCount, StreamOutputCaseCount, SrvCaseCount, TessellationCaseCount, ComputeCaseCount,
                  FeatureLevelCaseCount, LimitCaseCount, MsaaCaseCount, QueryCaseCount,
                  FormatCaseCount, FormatUavCaseCount, MipCaseCount, OmUavCaseCount, LinkageCaseCount;

/* srv.cpp */
ID3D11ShaderResourceView *Texel(Test &T, UINT Color);
char *FetchSource(Test &T, const UINT *Slots, UINT Count, const char *Tail);

enum
{
    VOLUMES_LOAD = 1,       /* VS and PS load mips; otherwise only SampleLevel reads the volumes */
    VOLUMES_GS = 2,         /* a geometry shader that reads views too */
    VOLUMES_SO = 4,         /* and writes what it read to a buffer */
};
void VolumeStages(Test &T, UINT Flags, UINT Samples, UINT VsTextures, UINT GsTextures, UINT PsTextures);

/* tess.cpp */
UINT MipSize(UINT Size, UINT Mip);
UINT VolumeColor(UINT Volume, UINT Mip, UINT x, UINT y, UINT z);
ID3D11ShaderResourceView *MippedVolume(Test &T, UINT Number, UINT Width, UINT Height, UINT Depth, UINT Levels = 4);

/* cs.cpp */
void ExpectTexels(Test &T, const char *What, ID3D11Resource *Texture, UINT Subresource, UINT Width, UINT Height,
                  UINT Depth, UINT Words, const UINT *Expected);

/* formats.cpp */
void TypedUavs(Test &T, bool Texture, bool Pixel);

/* limits.cpp */
UINT Many(UINT Seed, UINT Count);
UINT Array(UINT Seed, UINT Count);
char *ManySource(Test &T, UINT Count, const char *Tail);

/* queries.cpp */
void PredicatedCompute(Test &T);

/* gates.cpp */
extern const char *const GateNames[GATE_COUNT];
/* Set by QueryGates. The frequency is 0 while timestamps come from the clock of the CPU. */
extern UINT GpuTimestampHz;
extern bool KnowsGpuTimestampHz;
bool QueryGates(ID3D11Device *Device, UINT *Gates);
int GateCommand(const char *Argument);

void Print(const char *Format, ...);

struct Vec4
{
    float x, y, z, w;
};

struct Pixels
{
    UINT Width, Height;
    UINT *Data;
    UINT &At(UINT x, UINT y) { return Data[y * Width + x]; }
    void Rect(UINT x, UINT y, UINT w, UINT h, UINT Color)
    {
        for (UINT j = y; j < y + h; ++j)
            for (UINT i = x; i < x + w; ++i)
                At(i, j) = Color;
    }
};

/*
 * One case on a new device. Every object lives until the case ends. After the
 * first failed call Bad() is true and the case should return; calls made in
 * between do nothing.
 */
class Test
{
public:
    ID3D11Device *Dev;
    ID3D11DeviceContext *Ctx;
    UINT W, H;              /* Size of the targets; W and H macros in shaders. */

    bool Begin(ID3D11Device *Device, ID3D11DeviceContext *Context);
    void End();

    bool Bad() const { return Status != 0; }
    void Fail(const char *Format, ...);
    void Skip(const char *Format, ...);
    bool Check(HRESULT Hr, const char *What);

    void *Memory(size_t Bytes);
    void Own(IUnknown *Object);     /* Release it at the end of the case. */
    Pixels Image(UINT Color = CLEAR);

    ID3DBlob *Compile(const char *Profile, const char *Source, const D3D_SHADER_MACRO *Macros = NULL);
    ID3D11VertexShader *Vs(ID3DBlob *Code);
    ID3D11VertexShader *Vs(const char *Source) { return Vs(Compile("vs_4_0", Source)); }
    ID3D11GeometryShader *Gs(const char *Source, const D3D_SHADER_MACRO *Macros = NULL,
                             const char *Profile = "gs_4_0");
    ID3D11GeometryShader *Gs(ID3DBlob *Code, const D3D11_SO_DECLARATION_ENTRY *Entries, UINT Count,
                             const UINT *Strides, UINT StrideCount);
    ID3D11HullShader *Hs(const char *Source, const D3D_SHADER_MACRO *Macros = NULL);
    ID3D11DomainShader *Ds(ID3DBlob *Code);
    ID3D11DomainShader *Ds(const char *Source, const D3D_SHADER_MACRO *Macros = NULL)
    { return Ds(Compile("ds_5_0", Source, Macros)); }
    ID3D11PixelShader *Ps(const char *Source, const char *Profile = "ps_4_0");
    ID3D11ComputeShader *Cs(const char *Source, const D3D_SHADER_MACRO *Macros = NULL);
    ID3D11InputLayout *Layout(const D3D11_INPUT_ELEMENT_DESC *Elements, UINT Count, ID3DBlob *Code);

    ID3D11Buffer *Buffer(UINT Bind, const void *Data, UINT Bytes, UINT Misc = 0, UINT Stride = 0);
    ID3D11Buffer *FilledBuffer(UINT Bind, UINT Bytes, UINT Misc = 0, UINT Stride = 0);
    ID3D11Texture2D *Texture(DXGI_FORMAT Format, UINT Width, UINT Height, UINT Slices, UINT Bind,
                             const void *Data = NULL, UINT Pitch = 0);
    ID3D11Texture2D *Mips(DXGI_FORMAT Format, UINT Width, UINT Height, UINT Levels, UINT Slices, UINT Bind,
                          UINT Misc = 0, const D3D11_SUBRESOURCE_DATA *Initial = NULL);
    ID3D11Texture1D *Texture1d(const D3D11_TEXTURE1D_DESC &Desc, const D3D11_SUBRESOURCE_DATA *Initial = NULL);
    ID3D11Texture3D *Texture3d(const D3D11_TEXTURE3D_DESC &Desc, const D3D11_SUBRESOURCE_DATA *Initial = NULL);
    ID3D11ShaderResourceView *Srv(ID3D11Resource *Resource, const D3D11_SHADER_RESOURCE_VIEW_DESC *Desc = NULL);
    ID3D11ShaderResourceView *BufferSrv(const void *Data, UINT Bytes, DXGI_FORMAT Format, UINT Elements);
    ID3D11UnorderedAccessView *BufferUav(ID3D11Buffer *Buffer, DXGI_FORMAT Format, UINT Elements, UINT Flags = 0);
    ID3D11UnorderedAccessView *Uav(ID3D11Resource *Resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC *Desc = NULL);
    ID3D11RenderTargetView *Rtv(ID3D11Texture2D *Texture);
    ID3D11DepthStencilView *Dsv(ID3D11Texture2D *Texture);
    ID3D11SamplerState *Sampler(D3D11_FILTER Filter);
    ID3D11Query *Query(D3D11_QUERY Type);

    /* Bind Count cleared W x H targets, a full viewport and a cull-back state. */
    void Targets(UINT Width, UINT Height, UINT Count = 1, UINT Slices = 1);
    ID3D11Texture2D *Target(UINT Index) const { return Color[Index]; }
    ID3D11RenderTargetView *TargetView(UINT Index) const { return ColorView[Index]; }
    void Viewport(float x, float y, float w, float h);
    void Cull(D3D11_CULL_MODE Mode, bool Scissor = false);

    /* Bind a list of R32_UINT IDs, as "ID" of the vertex shader in Code. */
    void Ids(ID3DBlob *Code, const UINT *Values, UINT Count);
    void Topology(D3D11_PRIMITIVE_TOPOLOGY Topology) { if (!Bad()) Ctx->IASetPrimitiveTopology(Topology); }
    void Draw(UINT Count, UINT First = 0) { if (!Bad()) Ctx->Draw(Count, First); }

    /* Compute stage. A UAV keeps its counter unless Counter says otherwise. */
    void CsUav(UINT Slot, ID3D11UnorderedAccessView *View, UINT Counter = ~0U)
    { if (!Bad()) Ctx->CSSetUnorderedAccessViews(Slot, 1, &View, &Counter); }
    void CsSrv(UINT Slot, ID3D11ShaderResourceView *View) { if (!Bad()) Ctx->CSSetShaderResources(Slot, 1, &View); }
    void Dispatch(UINT x, UINT y = 1, UINT z = 1) { if (!Bad()) Ctx->Dispatch(x, y, z); }

    bool WaitIdle();
    bool Data(ID3D11Query *Query, void *Result, UINT Bytes);
    const UINT *ReadBuffer(ID3D11Buffer *Buffer, UINT Bytes);
    /* The texels of one subresource of that size, without gaps between rows and slices. */
    const void *ReadTexels(ID3D11Resource *Source, UINT Subresource, UINT Width, UINT Height, UINT Depth, UINT TexelBytes);
    Pixels ReadTexture(ID3D11Texture2D *Texture, UINT Slice = 0);

    void Expect(const Pixels &Expected, UINT Index = 0, UINT Slice = 0);
    void ExpectWords(const char *What, ID3D11Buffer *Buffer, const UINT *Expected, UINT Count);

    /* The outcome of the case. */
    UINT Status;            /* 0: good so far, 1: failed, 2: skipped */
    HRESULT Error;
    char Message[640];

private:
    template <class T> T *Keep(T *Object);
    IUnknown *Objects[1024];
    void *Blocks[256];
    UINT ObjectCount, BlockCount;
    ID3D11Texture2D *Color[8];
    ID3D11RenderTargetView *ColorView[8];
};

/* Pixel shader input P, C; helpers for positions and exact 8-bit colors. */
extern const char *const Prelude;
extern const char *const VsId;      /* passes the vertex ID buffer on as "ID" */
extern const char *const PsColor;   /* returns the interpolated color */
