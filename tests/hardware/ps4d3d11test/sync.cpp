/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Order of draws, copies and CPU writes that depend on each other
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The driver may run copies on another engine than draws, put several draws behind one fence,
 * and give a discarded resource other memory. None of that may change a pixel, so the cases
 * are the same whether GfxEngineWait, GfxBufferCopies, GfxDrawBatch or UmdStagedUpdates is on
 * or off. Each round changes what the next draw reads while the GPU is busy with earlier ones,
 * and the image shows the value that every draw saw.
 */
#include "test.h"

enum { SIDE = 64, CELL = 4, CELLS = (SIDE / CELL) * (SIDE / CELL) };

/* Three vertices that cover the viewport, with the ID of the draw. */
static const char DrawVs[] =
    "struct VO { nointerpolation uint id : ID; float4 p : SV_Position; };\n"
    "VO main(uint id : ID, uint i : SV_VertexID) {\n"
    "  VO o; i %= 3; o.id = id; o.p = float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); return o; }\n";
#define PS_INPUT "nointerpolation uint id : ID, float4 p : SV_Position"
#define UNPACK "float4 Unpack(uint v) { return float4(v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24) / 255.0; }\n" \
               "float4 Value(uint v) { return Unpack(v * 0x9e3779b1 >> 8 | 0xff000000); }\n"

/* An opaque color, different for nearby IDs. */
static UINT Value(UINT Id)
{
    return (Id * 0x9e3779b1U) >> 8 | 0xff000000U;
}

/* One target of SIDE x SIDE and draws with the IDs 0..Count-1. */
static void Begin(Test &T, UINT Count, const char *Ps, UINT TargetCount = 1)
{
    ID3DBlob *Code;
    UINT *Ids = (UINT *)T.Memory(Count * 3 * sizeof(UINT));

    for (UINT i = 0; i < Count * 3; ++i)
        Ids[i] = i / 3;
    T.Targets(SIDE, SIDE, TargetCount);
    Code = T.Compile("vs_4_0", DrawVs);
    T.Vs(Code);
    T.Ids(Code, Ids, Count * 3);
    T.Ps(Ps);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

static void Resource(Test &T, ID3D11ShaderResourceView *View, UINT Slot = 0)
{
    if (!T.Bad())
        T.Ctx->PSSetShaderResources(Slot, 1, &View);
}

static void DrawCell(Test &T, UINT Id)
{
    T.Viewport((float)(Id % (SIDE / CELL) * CELL), (float)(Id / (SIDE / CELL) * CELL), CELL, CELL);
    T.Draw(3, Id * 3);
}

/*
 * A millisecond or more of work, so that the GPU is behind the CPU when the next commands come.
 * It leaves the pixel shader, the target and the viewport of the case as they were.
 */
struct Heavy
{
    ID3D11PixelShader *Shader;
    ID3D11RenderTargetView *View;

    explicit Heavy(Test &T)
    {
        ID3D11PixelShader *Old = NULL;

        T.Ctx->PSGetShader(&Old, NULL, NULL);
        Shader = T.Ps("float4 main(" PS_INPUT ") : SV_Target {\n"
                      "  float2 v = p.xy * 0.01;\n"
                      "  [loop] for (uint i = 0; i < 200; ++i) v = frac(v.yx * 1.7 + v * v + 0.3);\n"
                      "  return float4(v, 0, 1); }\n");
        T.Ctx->PSSetShader(Old, NULL, 0);
        if (Old)
            Old->Release();
        View = T.Rtv(T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, 512, 512, 1, D3D11_BIND_RENDER_TARGET));
    }

    void Run(Test &T)
    {
        ID3D11PixelShader *OldShader = NULL;
        ID3D11RenderTargetView *OldView = NULL;
        D3D11_VIEWPORT OldViewport;
        UINT One = 1;

        if (T.Bad())
            return;
        T.Ctx->PSGetShader(&OldShader, NULL, NULL);
        T.Ctx->OMGetRenderTargets(1, &OldView, NULL);
        T.Ctx->RSGetViewports(&One, &OldViewport);
        T.Ctx->PSSetShader(Shader, NULL, 0);
        T.Ctx->OMSetRenderTargets(1, &View, NULL);
        T.Viewport(0, 0, 512, 512);
        for (UINT i = 0; i < 3; ++i)
            T.Draw(3);
        T.Ctx->PSSetShader(OldShader, NULL, 0);
        T.Ctx->OMSetRenderTargets(1, &OldView, NULL);
        T.Ctx->RSSetViewports(1, &OldViewport);
        if (OldShader)
            OldShader->Release();
        if (OldView)
            OldView->Release();
        T.Ctx->Flush();
    }
};

/* ---------------------------------------------------------- GPU copies -- */

/* Draws that show the color at DWORD Word of the vertex buffer: the first vertex decides. */
static const char WordPs[] = UNPACK "float4 main(" PS_INPUT ") : SV_Target { return Unpack(id); }\n";

static void DrawWord(Test &T, ID3D11Buffer *Buffer, UINT Word, UINT x, UINT y, UINT w, UINT h)
{
    const UINT Stride = sizeof(UINT), Offset = Word * sizeof(UINT);

    T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Offset);
    T.Viewport((float)x, (float)y, (float)w, (float)h);
    T.Draw(3);
}

/* Each cell shows both ends of a vertex buffer that a copy replaced just before. */
static void CopyBuffer(Test &T, UINT Words, UINT Versions)
{
    UINT *Data = (UINT *)T.Memory(Versions * Words * sizeof(UINT));
    ID3D11Buffer *From, *Live;
    Pixels Image;

    for (UINT i = 0; i < Versions * Words; ++i)
        Data[i] = Value(i);
    Begin(T, 1, WordPs);
    From = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Data, Versions * Words * sizeof(UINT));
    Live = T.FilledBuffer(D3D11_BIND_VERTEX_BUFFER, Words * sizeof(UINT));
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < CELLS && !T.Bad(); ++i)
    {
        const UINT First = i % Versions * Words, x = i % 16 * CELL, y = i / 16 * CELL;
        const D3D11_BOX Box = {First * 4, 0, 0, (First + Words) * 4, 1, 1};

        if (i % 64 == 0)
            Work.Run(T);
        T.Ctx->CopySubresourceRegion(Live, 0, 0, 0, 0, From, 0, &Box);
        DrawWord(T, Live, 0, x, y, 2, CELL);
        DrawWord(T, Live, Words - 3, x + 2, y, 2, CELL);
        Image.Rect(x, y, 2, CELL, Value(First));
        Image.Rect(x + 2, y, 2, CELL, Value(First + Words - 3));
    }
    T.Expect(Image);
}

static void CopySmallBuffer(Test &T)
{
    CopyBuffer(T, 16, CELLS);
}

/* More than GfxBufferCopies takes, so this stays on the copy engine. */
static void CopyLargeBuffer(Test &T)
{
    CopyBuffer(T, 128 * 1024, 4);
}

/* Draw, copy the result to a texture, and draw with that: one lost wait spoils all later links. */
static void CopyTextureChain(Test &T)
{
    enum { LINKS = 250 };
    UINT First[CELL * CELL];
    ID3D11Texture2D *Live;
    Pixels Image;

    for (UINT i = 0; i < ARRAYSIZE(First); ++i)
        First[i] = PIXEL(0, i * 16, 128, 255);
    Begin(T, LINKS, "Texture2D Live : register(t0);\n"
          "float4 main(" PS_INPUT ") : SV_Target {\n"
          "  return Live.Load(int3((uint2)p.xy % 4, 0)) + float4(1 / 255.0, 0, 0, 0); }\n");
    Live = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, CELL, CELL, 1, D3D11_BIND_SHADER_RESOURCE, First, CELL * 4);
    Resource(T, T.Srv(Live));
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < LINKS && !T.Bad(); ++i)
    {
        const UINT x = i % 16 * CELL, y = i / 16 * CELL;
        const D3D11_BOX Box = {x, y, 0, x + CELL, y + CELL, 1};

        if (i % 64 == 0)
            Work.Run(T);
        DrawCell(T, i);
        T.Ctx->CopySubresourceRegion(Live, 0, 0, 0, 0, T.Target(0), 0, &Box);
        for (UINT j = 0; j < ARRAYSIZE(First); ++j)
            Image.At(x + j % CELL, y + j / CELL) = First[j] + i + 1;
    }
    T.Expect(Image);
}

/* ------------------------------------------------------ runs of draws -- */

/* Two textures take turns as target and source. Every pass has 16 draws. */
static void PingPong(Test &T)
{
    enum { PASSES = 200, TILE = SIDE / 4 };
    UINT *First = (UINT *)T.Memory(SIDE * SIDE * sizeof(UINT));
    ID3D11RenderTargetView *Targets[2];
    ID3D11ShaderResourceView *Views[2];
    ID3D11Texture2D *Textures[2];
    Pixels Got;

    for (UINT i = 0; i < SIDE * SIDE; ++i)
        First[i] = PIXEL(i % 50, i / SIDE * 3, i * 7, 255);
    Begin(T, 1, "Texture2D Last : register(t0);\n"
          "float4 main(" PS_INPUT ") : SV_Target {\n"
          "  return Last.Load(int3((uint)(p.x + 1) % 64, p.y, 0)) + float4(1 / 255.0, 0, 0, 0); }\n");
    for (UINT i = 0; i < 2; ++i)
    {
        Textures[i] = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, 1,
                                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, First, SIDE * 4);
        Targets[i] = T.Rtv(Textures[i]);
        Views[i] = T.Srv(Textures[i]);
    }
    Heavy Work(T);
    for (UINT Pass = 0; Pass < PASSES && !T.Bad(); ++Pass)
    {
        if (Pass % 64 == 0)
            Work.Run(T);
        Resource(T, NULL);
        T.Ctx->OMSetRenderTargets(1, &Targets[~Pass & 1], NULL);
        Resource(T, Views[Pass & 1]);
        for (UINT i = 0; i < 16; ++i)
        {
            T.Viewport((float)(i % 4 * TILE), (float)(i / 4 * TILE), TILE, TILE);
            T.Draw(3);
        }
    }
    Got = T.ReadTexture(Textures[PASSES & 1]);
    for (UINT y = 0; y < SIDE && !T.Bad(); ++y)
        for (UINT x = 0; x < SIDE; ++x)
        {
            const UINT Expected = First[y * SIDE + (x + PASSES) % SIDE] + PASSES;
            if (Got.At(x, y) != Expected)
            {
                T.Fail("pixel (%u,%u) is %08x after %u passes, expected %08x", x, y, Got.At(x, y), (UINT)PASSES,
                       Expected);
                break;
            }
        }
}

/* Overlapping draws, where the last one wins, to two targets in turns, and one that adds up. */
static void DrawRun(Test &T)
{
    enum { DRAWS = 1536, SQUARE = 16 };
    D3D11_BLEND_DESC Blend = {};
    ID3D11BlendState *Add = NULL;
    ID3D11RenderTargetView *View;
    Pixels Images[3];

    Begin(T, DRAWS, UNPACK "float4 main(" PS_INPUT ") : SV_Target { return Value(id); }\n", 3);
    for (UINT i = 0; i < 3; ++i)
        Images[i] = T.Image();
    Heavy Work(T);
    if (T.Bad())
        return;
    Work.Run(T);
    for (UINT i = 0; i < DRAWS; ++i)
    {
        const UINT Index = i / 7 % 2, x = i * 5 % (SIDE - SQUARE + 1), y = i * 11 % (SIDE - SQUARE + 1);

        View = T.TargetView(Index);
        if (i % 7 == 0)
            T.Ctx->OMSetRenderTargets(1, &View, NULL);
        T.Viewport((float)x, (float)y, SQUARE, SQUARE);
        T.Draw(3, i * 3);
        Images[Index].Rect(x, y, SQUARE, SQUARE, Value(i));
    }

    /* The clear color has 0x40 in each channel. */
    T.Ps("float4 main(" PS_INPUT ") : SV_Target { return float4(1, 0, 1, 0) / 255.0; }\n");
    Blend.RenderTarget[0].BlendEnable = TRUE;
    Blend.RenderTarget[0].SrcBlend = Blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    Blend.RenderTarget[0].SrcBlendAlpha = Blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    Blend.RenderTarget[0].BlendOp = Blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    Blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (!T.Check(T.Dev->CreateBlendState(&Blend, &Add), "CreateBlendState"))
        return;
    T.Own(Add);
    T.Ctx->OMSetBlendState(Add, NULL, ~0U);
    View = T.TargetView(2);
    T.Ctx->OMSetRenderTargets(1, &View, NULL);
    T.Viewport(0, 0, SIDE, SIDE);
    for (UINT i = 0; i < 180; ++i)
        T.Draw(3);
    Images[2].Rect(0, 0, SIDE, SIDE, CLEAR + PIXEL(180, 0, 180, 0));
    for (UINT i = 0; i < 3; ++i)
        T.Expect(Images[i], i);
}

/* ------------------------------------------- UpdateSubresource and Map -- */

/*
 * A resource of 64 blocks of 16 DWORDs. Each round replaces one block, every 16th round all of
 * them, and the cell shows the new block above the one of the round before.
 */
enum { BLOCKS = 64, WORDS = BLOCKS * 16 };

static void UpdateBuffer(Test &T)
{
    UINT *Words = (UINT *)T.Memory(WORDS * sizeof(UINT)), Upload[16];
    ID3D11Buffer *Live;
    Pixels Image;

    for (UINT i = 0; i < WORDS; ++i)
        Words[i] = Value(100000 + i);
    Begin(T, 1, WordPs);
    Live = T.Buffer(D3D11_BIND_VERTEX_BUFFER, Words, WORDS * sizeof(UINT));
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < CELLS && !T.Bad(); ++i)
    {
        const UINT Block = i % BLOCKS;
        const D3D11_BOX Box = {Block * 64, 0, 0, Block * 64 + 64, 1, 1};

        if (i % 64 == 0)
            Work.Run(T);
        if (i % 16 == 15)
        {
            for (UINT j = 0; j < WORDS; ++j)
                Words[j] = Value(200000 + i * WORDS + j);
            T.Ctx->UpdateSubresource(Live, 0, NULL, Words, 0, 0);
        }
        else
        {
            for (UINT j = 0; j < 16; ++j)
                Words[Block * 16 + j] = Upload[j] = Value(i * 16 + j);
            T.Ctx->UpdateSubresource(Live, 0, &Box, Upload, 0, 0);
        }
        memset(Upload, 0xcc, sizeof(Upload)); /* The call has copied it. */
        for (UINT j = 0; j < 4; ++j)
        {
            const UINT Word = (j < 2 ? Block : (Block + BLOCKS - 1) % BLOCKS) * 16 + (j % 2 ? 13 : 0);
            const UINT x = i % 16 * CELL + j % 2 * 2, y = i / 16 * CELL + j / 2 * 2;

            DrawWord(T, Live, Word, x, y, 2, 2);
            Image.Rect(x, y, 2, 2, Words[Word]);
        }
    }
    T.Expect(Image);
}

static void UpdateTexture(Test &T)
{
    enum { ACROSS = 8, EDGE = ACROSS * CELL };
    UINT *Texels = (UINT *)T.Memory(WORDS * sizeof(UINT)), Upload[16];
    ID3D11Texture2D *Live;
    Pixels Image;

    for (UINT i = 0; i < WORDS; ++i)
        Texels[i] = Value(100000 + i);
    Begin(T, CELLS, "Texture2D Live : register(t0);\n"
          "float4 main(" PS_INPUT ") : SV_Target {\n"
          "  uint2 q = (uint2)p.xy % 4; uint b = (q.y < 2 ? id : id + 63) % 64;\n"
          "  return Live.Load(int3(uint2(b % 8, b / 8) * 4 + q, 0)); }\n");
    Live = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, EDGE, EDGE, 1, D3D11_BIND_SHADER_RESOURCE, Texels, EDGE * 4);
    Resource(T, T.Srv(Live));
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < CELLS && !T.Bad(); ++i)
    {
        const UINT Block = i % BLOCKS, Before = (Block + BLOCKS - 1) % BLOCKS;
        const UINT x = Block % ACROSS * CELL, y = Block / ACROSS * CELL;
        const D3D11_BOX Box = {x, y, 0, x + CELL, y + CELL, 1};

        if (i % 64 == 0)
            Work.Run(T);
        if (i % 16 == 15)
        {
            for (UINT j = 0; j < WORDS; ++j)
                Texels[j] = Value(200000 + i * WORDS + j);
            T.Ctx->UpdateSubresource(Live, 0, NULL, Texels, EDGE * 4, 0);
        }
        else
        {
            for (UINT j = 0; j < 16; ++j)
                Texels[(y + j / CELL) * EDGE + x + j % CELL] = Upload[j] = Value(i * 16 + j);
            T.Ctx->UpdateSubresource(Live, 0, &Box, Upload, CELL * 4, 0);
        }
        memset(Upload, 0xcc, sizeof(Upload));
        DrawCell(T, i);
        for (UINT j = 0; j < 16; ++j)
        {
            const UINT Shown = j < 8 ? Block : Before;
            Image.At(i % 16 * CELL + j % CELL, i / 16 * CELL + j / CELL) =
                Texels[(Shown / ACROSS * CELL + j / CELL) * EDGE + Shown % ACROSS * CELL + j % CELL];
        }
    }
    T.Expect(Image);
}

static ID3D11Buffer *DynamicBuffer(Test &T, UINT Bind, UINT Bytes)
{
    const D3D11_BUFFER_DESC Desc = {Bytes, D3D11_USAGE_DYNAMIC, Bind, D3D11_CPU_ACCESS_WRITE, 0, 0};
    ID3D11Buffer *Result = NULL;

    if (!T.Check(T.Dev->CreateBuffer(&Desc, NULL, &Result), "CreateBuffer (dynamic)"))
        return NULL;
    T.Own(Result);
    return Result;
}

static void *Map(Test &T, ID3D11Resource *Resource, D3D11_MAP Type, UINT *Pitch = NULL)
{
    D3D11_MAPPED_SUBRESOURCE Mapped = {};

    if (T.Bad() || !T.Check(T.Ctx->Map(Resource, 0, Type, 0, &Mapped), "Map"))
        return NULL;
    if (Pitch)
        *Pitch = Mapped.RowPitch;
    return Mapped.pData;
}

enum { SMALL = 2, SMALLS = (SIDE / SMALL) * (SIDE / SMALL) };

static void DrawSmall(Test &T, UINT Index, UINT First)
{
    T.Viewport((float)(Index % (SIDE / SMALL) * SMALL), (float)(Index / (SIDE / SMALL) * SMALL), SMALL, SMALL);
    T.Draw(3, First);
}

/* A new dynamic and a new default constant buffer for each of 1024 draws. */
static void DiscardConstants(Test &T)
{
    ID3D11Buffer *Dynamic, *Default;
    UINT Words[64] = {};
    Pixels Image;

    Begin(T, 1, "cbuffer A : register(b0) { uint4 a[16]; };\n"
          "cbuffer B : register(b1) { uint4 b[16]; };\n" UNPACK
          "float4 main(" PS_INPUT ") : SV_Target { return Unpack((uint)p.x % 2 ? b[15].w : a[15].w); }\n");
    Dynamic = DynamicBuffer(T, D3D11_BIND_CONSTANT_BUFFER, sizeof(Words));
    Default = T.Buffer(D3D11_BIND_CONSTANT_BUFFER, Words, sizeof(Words));
    if (T.Bad())
        return;
    T.Ctx->PSSetConstantBuffers(0, 1, &Dynamic);
    T.Ctx->PSSetConstantBuffers(1, 1, &Default);
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < SMALLS && !T.Bad(); ++i)
    {
        void *Data;

        if (i % 256 == 0)
            Work.Run(T);
        Words[63] = Value(i);
        Data = Map(T, Dynamic, D3D11_MAP_WRITE_DISCARD);
        if (!Data)
            return;
        memcpy(Data, Words, sizeof(Words));
        T.Ctx->Unmap(Dynamic, 0);
        Words[63] = Value(i + 5000);
        T.Ctx->UpdateSubresource(Default, 0, NULL, Words, 0, 0);
        DrawSmall(T, i, 0);
        Image.Rect(i % 32 * SMALL, i / 32 * SMALL, 1, SMALL, Value(i));
        Image.Rect(i % 32 * SMALL + 1, i / 32 * SMALL, 1, SMALL, Value(i + 5000));
    }
    T.Expect(Image);
}

/* Room for eight draws, filled with NO_OVERWRITE and then discarded, as games stream vertices. */
static void DiscardVertices(Test &T)
{
    enum { ROOM = 8 };
    const UINT Stride = sizeof(UINT), Offset = 0;
    ID3D11Buffer *Vertices;
    Pixels Image;

    Begin(T, 1, UNPACK "float4 main(" PS_INPUT ") : SV_Target { return Value(id); }\n");
    Vertices = DynamicBuffer(T, D3D11_BIND_VERTEX_BUFFER, ROOM * 3 * sizeof(UINT));
    if (T.Bad())
        return;
    T.Ctx->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < SMALLS && !T.Bad(); ++i)
    {
        const UINT First = i % ROOM * 3;
        UINT *Data;

        if (i % 256 == 0)
            Work.Run(T); /* It reads only positions, which do not depend on the buffer. */
        Data = (UINT *)Map(T, Vertices, First ? D3D11_MAP_WRITE_NO_OVERWRITE : D3D11_MAP_WRITE_DISCARD);
        if (!Data)
            return;
        Data[First] = Data[First + 1] = Data[First + 2] = i;
        T.Ctx->Unmap(Vertices, 0);
        DrawSmall(T, i, First);
        Image.Rect(i % 32 * SMALL, i / 32 * SMALL, SMALL, SMALL, Value(i));
    }
    T.Expect(Image);
}

/* Discards of a small and of a 1 MiB texture, which has fewer copies, checked at both ends. */
static void DiscardTexture(Test &T)
{
    static const UINT Sizes[2] = {16, 512};
    ID3D11Texture2D *Textures[2] = {};
    Pixels Image;

    Begin(T, CELLS, "Texture2D Small : register(t0); Texture2D Large : register(t1);\n"
          "float4 main(" PS_INPUT ") : SV_Target {\n"
          "  uint2 q = (uint2)p.xy % 4;\n"
          "  if (q.x < 2) return Small.Load(int3(q.y < 2 ? 0 : 15, q.y < 2 ? 0 : 15, 0));\n"
          "  return Large.Load(int3(q.y < 2 ? 0 : 511, q.y < 2 ? 0 : 511, 0)); }\n");
    for (UINT i = 0; i < 2; ++i)
    {
        const D3D11_TEXTURE2D_DESC Desc = {Sizes[i], Sizes[i], 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                                           D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0};
        if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &Textures[i]), "CreateTexture2D (dynamic)"))
            return;
        T.Own(Textures[i]);
        Resource(T, T.Srv(Textures[i]), i);
    }
    Image = T.Image();
    Heavy Work(T);
    for (UINT i = 0; i < CELLS && !T.Bad(); ++i)
    {
        if (i % 64 == 0)
            Work.Run(T);
        for (UINT j = 0; j < 2; ++j)
        {
            UINT Pitch;
            BYTE *Data = (BYTE *)Map(T, Textures[j], D3D11_MAP_WRITE_DISCARD, &Pitch);

            if (!Data)
                return;
            ((UINT *)Data)[0] = Value(i * 4 + j * 2);
            ((UINT *)(Data + (Sizes[j] - 1) * Pitch))[Sizes[j] - 1] = Value(i * 4 + j * 2 + 1);
            T.Ctx->Unmap(Textures[j], 0);
            Image.Rect(i % 16 * CELL + j * 2, i / 16 * CELL, 2, 2, Value(i * 4 + j * 2));
            Image.Rect(i % 16 * CELL + j * 2, i / 16 * CELL + 2, 2, 2, Value(i * 4 + j * 2 + 1));
        }
        DrawCell(T, i);
    }
    T.Expect(Image);
}

/* ------------------------------------------------------ memory pressure -- */

/*
 * More textures than the 192 MiB RAM segment holds, each used by a submission of its own. Every
 * pass adds one to all of them, so a command buffer that the kernel refuses while others pin the
 * memory leaves a texture behind. Moving 4 MiB can take long, so the passes end after 20 s.
 *
 * ps4d3d11 prefers VRAM for plain render targets (Ps4TexturePrefersVram), but not for textures with
 * a misc flag. Those may only be in the RAM segment, so each target has GENERATE_MIPS and one level.
 */
static void MemoryPressure(Test &T)
{
    enum { EDGE = 1024, TEXTURES = 72, PASSES = 6, CORNER = 16 };
    static const UINT Start = PIXEL(8, 16, 32, 64);
    const float Clear[4] = {8 / 255.0f, 16 / 255.0f, 32 / 255.0f, 64 / 255.0f};
    ID3D11Texture2D *Textures[TEXTURES], *Check;
    ID3D11RenderTargetView *Views[TEXTURES];
    D3D11_BLEND_DESC Blend = {};
    ID3D11BlendState *Add = NULL;
    DWORD Begun;
    UINT Count = 0, Pass = 0;
    Pixels Got;

    Begin(T, 1, "float4 main(" PS_INPUT ") : SV_Target { return float4(1, 1, 1, 1) / 255.0; }\n");
    Blend.RenderTarget[0].BlendEnable = TRUE;
    Blend.RenderTarget[0].SrcBlend = Blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    Blend.RenderTarget[0].SrcBlendAlpha = Blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    Blend.RenderTarget[0].BlendOp = Blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    Blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (T.Bad() || !T.Check(T.Dev->CreateBlendState(&Blend, &Add), "CreateBlendState"))
        return;
    T.Own(Add);
    Heavy Work(T);
    for (; Count < TEXTURES && !T.Bad(); ++Count)
    {
        const D3D11_TEXTURE2D_DESC Desc = {EDGE, EDGE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
                                           D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
                                           0, D3D11_RESOURCE_MISC_GENERATE_MIPS};
        const HRESULT Hr = T.Dev->CreateTexture2D(&Desc, NULL, &Textures[Count]);

        /* No room for another one is not a failure: what exists must still work. */
        if (Hr == E_OUTOFMEMORY)
            break;
        if (!T.Check(Hr, "CreateTexture2D"))
            return;
        T.Own(Textures[Count]);
        Views[Count] = T.Rtv(Textures[Count]);
        if (!T.Bad())
            T.Ctx->ClearRenderTargetView(Views[Count], Clear);
    }
    if (T.Bad())
        return;
    if (Count < 8)
    {
        T.Fail("only %u textures of 4 MiB fit", Count);
        return;
    }

    T.Ctx->OMSetBlendState(Add, NULL, ~0U);
    Begun = GetTickCount();
    for (; Pass < PASSES && (Pass < 2 || GetTickCount() - Begun < 20000); ++Pass)
    {
        for (UINT i = 0; i < Count; ++i)
        {
            if (i % 8 == 0)
            {
                /* Keeps the next eight submissions, and what they pin, waiting. */
                T.Ctx->OMSetBlendState(NULL, NULL, ~0U);
                Work.Run(T);
                T.Ctx->OMSetBlendState(Add, NULL, ~0U);
            }
            T.Ctx->OMSetRenderTargets(1, &Views[i], NULL);
            T.Viewport(0, 0, CORNER, CORNER);
            T.Draw(3);
            T.Viewport(EDGE - CORNER, EDGE - CORNER, CORNER, CORNER);
            T.Draw(3);
            T.Ctx->Flush();
        }
        /* Also for the time limit, which must count the work and not only its submission. */
        if (!T.WaitIdle())
            return;
    }
    Print("  %u textures of 4 MiB, %u passes in %lu ms", Count, Pass, GetTickCount() - Begun);

    /* Three texels of each: both corners that were drawn, and the middle, which was not. */
    Check = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, TEXTURES, 3, 1, D3D11_BIND_SHADER_RESOURCE);
    for (UINT i = 0; i < Count && !T.Bad(); ++i)
        for (UINT j = 0; j < 3; ++j)
        {
            const UINT At = j * (EDGE - 1) / 2;
            const D3D11_BOX Box = {At, At, 0, At + 1, At + 1, 1};
            T.Ctx->CopySubresourceRegion(Check, 0, i, j, 0, Textures[i], 0, &Box);
        }
    Got = T.ReadTexture(Check);
    for (UINT i = 0; i < Count && !T.Bad(); ++i)
        for (UINT j = 0; j < 3; ++j)
        {
            const UINT Expected = Start + (j == 1 ? 0 : Pass * 0x01010101U);
            if (Got.At(i, j) != Expected)
            {
                T.Fail("texture %u of %u, %s: got %08x after %u passes, expected %08x", i, Count,
                       j == 0 ? "first corner" : j == 1 ? "middle" : "last corner", Got.At(i, j), Pass, Expected);
                break;
            }
        }
}

const Case SyncCases[] =
{
    {"sync_copy_small_buffer", 0, CopySmallBuffer, "256 copies of 64 bytes, each read by the next draw"},
    {"sync_copy_large_buffer", 0, CopyLargeBuffer, "256 copies of 512 KiB, each read by the next draw"},
    {"sync_copy_texture_chain", 0, CopyTextureChain, "250 times draw, copy the result, draw with it"},
    {"sync_ping_pong", 0, PingPong, "200 passes of 16 draws that read the target of the last pass"},
    {"sync_draw_run", 0, DrawRun, "1536 overlapping draws to two targets, 180 that add up"},
    {"sync_update_buffer", 0, UpdateBuffer, "UpdateSubresource of a buffer between draws that read it"},
    {"sync_update_texture", 0, UpdateTexture, "UpdateSubresource of a texture between draws that read it"},
    {"sync_discard_constants", 0, DiscardConstants, "1024 draws with new dynamic and default constants"},
    {"sync_discard_vertices", 0, DiscardVertices, "1024 draws from a buffer with NO_OVERWRITE and DISCARD"},
    {"sync_discard_texture", 0, DiscardTexture, "256 discards of a small and a 1 MiB texture"},
    {"sync_memory_pressure", 0, MemoryPressure, "submissions that use 288 MiB of targets outside VRAM in turns"},
};
const UINT SyncCaseCount = ARRAYSIZE(SyncCases);
