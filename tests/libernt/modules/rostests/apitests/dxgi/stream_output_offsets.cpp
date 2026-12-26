/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     D3D11 stream-output offsets and per-buffer append
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <apitest.h>
#include <d3d11.h>
#include <d3dcompiler.h>

static void
TestStreamOutputOffsets(ID3D11Device *Device, ID3D11DeviceContext *Context, decltype(&D3DCompile) Compile)
{
    static const char Source[] =
        "struct Output { float4 position : SV_Position; uint marker : MARKER; };"
        "Output main(uint marker : MARKER) {"
        "  Output o; o.position = float4(0, 0, 0, 1); o.marker = marker; return o;"
        "}";
    static const D3D11_INPUT_ELEMENT_DESC Element = {"MARKER", 0, DXGI_FORMAT_R32_UINT, 0, 0,
            D3D11_INPUT_PER_VERTEX_DATA, 0};
    static const D3D11_SO_DECLARATION_ENTRY Entry = {0, "MARKER", 0, 0, 1, 0};
    static const UINT Vertices[] = {11, 12, 21, 31, 41, 42};
    const UINT Stride = sizeof(UINT);
    const UINT VertexOffset = 0;
    const UINT Fill = 0xfeedface;
    const UINT Initial[] = {Fill, Fill, Fill, Fill, Fill, Fill, Fill, Fill, Fill, Fill};
    const UINT Expected[][ARRAYSIZE(Initial)] =
    {
        {Fill, Fill, 11, 12, 31, Fill, Fill, Fill, Fill, Fill},
        {Fill, Fill, Fill, Fill, Fill, 21, 41, 42, Fill, Fill},
    };
    static const struct
    {
        UINT Buffer, Offset, First, Count;
    } Writes[] =
    {
        {0, 2 * sizeof(UINT), 0, 2},
        {1, 5 * sizeof(UINT), 2, 1},
        {0, ~0u, 3, 1},
        {1, ~0u, 4, 2},
    };

    ID3DBlob *Code = NULL;
    ID3D11InputLayout *Layout = NULL;
    ID3D11VertexShader *Vs = NULL;
    ID3D11GeometryShader *So = NULL;
    ID3D11Buffer *VertexBuffer = NULL;
    ID3D11Buffer *Buffers[ARRAYSIZE(Expected)] = {};
    ID3D11Buffer *Staging = NULL;
    D3D11_BUFFER_DESC Desc = {};
    D3D11_SUBRESOURCE_DATA Data = {};

    HRESULT Hr = Compile(Source, sizeof(Source) - 1, NULL, NULL, NULL, "main", "vs_5_0", 0, 0, &Code, NULL);
    ok(SUCCEEDED(Hr), "D3DCompile failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;
    Hr = Device->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Vs);
    ok(SUCCEEDED(Hr), "CreateVertexShader failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;
    Hr = Device->CreateInputLayout(&Element, 1, Code->GetBufferPointer(), Code->GetBufferSize(), &Layout);
    ok(SUCCEEDED(Hr), "CreateInputLayout failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;
    Hr = Device->CreateGeometryShaderWithStreamOutput(Code->GetBufferPointer(), Code->GetBufferSize(),
            &Entry, 1, &Stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &So);
    ok(SUCCEEDED(Hr), "CreateGeometryShaderWithStreamOutput failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;

    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.ByteWidth = sizeof(Vertices);
    Desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    Data.pSysMem = Vertices;
    Hr = Device->CreateBuffer(&Desc, &Data, &VertexBuffer);
    ok(SUCCEEDED(Hr), "CreateBuffer vertices failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;

    Desc.ByteWidth = sizeof(Initial);
    Desc.BindFlags = D3D11_BIND_STREAM_OUTPUT;
    Data.pSysMem = Initial;
    for (UINT i = 0; i < ARRAYSIZE(Buffers); ++i)
    {
        Hr = Device->CreateBuffer(&Desc, &Data, &Buffers[i]);
        ok(SUCCEEDED(Hr), "CreateBuffer SO %u failed: %#lx\n", i, Hr);
        if (FAILED(Hr)) goto Done;
    }
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Hr = Device->CreateBuffer(&Desc, NULL, &Staging);
    ok(SUCCEEDED(Hr), "CreateBuffer staging failed: %#lx\n", Hr);
    if (FAILED(Hr)) goto Done;

    Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    Context->IASetInputLayout(Layout);
    Context->IASetVertexBuffers(0, 1, &VertexBuffer, &Stride, &VertexOffset);
    Context->VSSetShader(Vs, NULL, 0);
    Context->GSSetShader(So, NULL, 0);
    for (const auto &Write : Writes)
    {
        Context->SOSetTargets(1, &Buffers[Write.Buffer], &Write.Offset);
        Context->Draw(Write.Count, Write.First);
    }
    Context->SOSetTargets(0, NULL, NULL);

    for (UINT i = 0; i < ARRAYSIZE(Buffers); ++i)
    {
        D3D11_MAPPED_SUBRESOURCE Mapped = {};
        Context->CopyResource(Staging, Buffers[i]);
        Hr = Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped);
        ok(SUCCEEDED(Hr) && Mapped.pData, "Map SO readback %u: %#lx, data %p\n", i, Hr, Mapped.pData);
        if (FAILED(Hr)) continue;
        const UINT *Words = static_cast<const UINT *>(Mapped.pData);
        if (Words)
            for (UINT j = 0; j < ARRAYSIZE(Initial); ++j)
                ok(Words[j] == Expected[i][j], "Buffer %u, byte %u: got %#x, expected %#x\n",
                   i, j * Stride, Words[j], Expected[i][j]);
        Context->Unmap(Staging, 0);
    }

Done:
    if (Staging) Staging->Release();
    for (auto *Buffer : Buffers)
        if (Buffer) Buffer->Release();
    if (VertexBuffer) VertexBuffer->Release();
    if (So) So->Release();
    if (Vs) Vs->Release();
    if (Layout) Layout->Release();
    if (Code) Code->Release();
}

START_TEST(stream_output_offsets)
{
    HMODULE Runtime = LoadLibraryW(L"d3d11.dll");
    HMODULE Compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto Create = Runtime ? reinterpret_cast<decltype(&D3D11CreateDevice)>(
            GetProcAddress(Runtime, "D3D11CreateDevice")) : NULL;
    auto Compile = Compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(Compiler, "D3DCompile")) : NULL;
    if (Create && Compile)
    {
        const D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;
        ID3D11Device *Device = NULL;
        ID3D11DeviceContext *Context = NULL;
        HRESULT Hr = Create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &Level, 1,
                            D3D11_SDK_VERSION, &Device, NULL, &Context);
        if (SUCCEEDED(Hr))
        {
            TestStreamOutputOffsets(Device, Context, Compile);
            Context->Release();
            Device->Release();
        }
        else
            skip("Hardware D3D11 FL 11_0 unavailable: %#lx\n", Hr);
    }
    else
        skip("D3D11CreateDevice or D3DCompile unavailable\n");
    if (Compiler) FreeLibrary(Compiler);
    if (Runtime) FreeLibrary(Runtime);
}
