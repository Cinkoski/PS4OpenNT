/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Command line, log, watchdog and Direct3D helpers
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "test.h"
#include <dxgi.h>
#include <d3d11sdklayers.h>
#include <stdarg.h>

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef HRESULT (WINAPI *COMPILE)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *,
        ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);

static HANDLE Log = INVALID_HANDLE_VALUE;
static CREATE_DEVICE CreateDevice;
static COMPILE CompileShader;
static UINT GpuTimeout = 15000;
static volatile LONG CaseStart;
static volatile LONG WatchdogLimit = 60000;
static const char *volatile CaseName;

const char *const Prelude =
    "struct GO { float4 p : SV_Position; float4 c : COLOR; };\n"
    /* Center of a pixel, and corner between pixels. */
    "float4 Center(float x, float y) { return float4((x + 0.5) / (W / 2) - 1, 1 - (y + 0.5) / (H / 2), 0.5, 1); }\n"
    "float4 Corner(float x, float y) { return float4(x / (W / 2) - 1, 1 - y / (H / 2), 0.5, 1); }\n"
    "float4 Color(uint r, uint g, uint b, uint a) { return float4(r, g, b, a) / 255.0; }\n";
const char *const VsId =
    "struct VO { uint id : ID; };\n"
    "VO main(uint id : ID) { VO o; o.id = id; return o; }\n";
const char *const PsColor =
    "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target { return c; }\n";

/* ---------------------------------------------------------------- output -- */

/* A crash or a hang must not lose a line, so each one goes to the disk. */
void Print(const char *Format, ...)
{
    char Line[1200];
    va_list Args;
    DWORD Written;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Line, sizeof(Line) - 3, Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Line) - 3)
        Length = sizeof(Line) - 3;
    Line[Length++] = '\r';
    Line[Length++] = '\n';
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Line, Length, &Written, NULL);
    if (Log != INVALID_HANDLE_VALUE)
    {
        WriteFile(Log, Line, Length, &Written, NULL);
        FlushFileBuffers(Log);
    }
}

static DWORD WINAPI Watchdog(void *)
{
    for (;;)
    {
        Sleep(500);
        const char *Name = CaseName;
        if (Name != NULL && (LONG)GetTickCount() - CaseStart > WatchdogLimit)
        {
            Print("FAIL %s: hang, no progress for %ld s; stopping here", Name, WatchdogLimit / 1000);
            Print("To continue: run the other cases by name, or all but this one with -skip %s", Name);
            TerminateProcess(GetCurrentProcess(), 3);
        }
    }
}

/* --------------------------------------------------------------- outcome -- */

bool Test::Begin(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    memset(this, 0, sizeof(*this));
    Dev = Device;
    Ctx = Context;
    W = H = 32;
    Cull(D3D11_CULL_BACK);
    return !Bad();
}

void Test::End()
{
    Ctx->ClearState();
    while (ObjectCount)
        Objects[--ObjectCount]->Release();
    while (BlockCount)
        free(Blocks[--BlockCount]);
    Ctx->Flush();
}

void Test::Fail(const char *Format, ...)
{
    va_list Args;

    if (Status)
        return;
    Status = 1;
    va_start(Args, Format);
    _vsnprintf(Message, sizeof(Message) - 1, Format, Args);
    va_end(Args);
}

void Test::Skip(const char *Format, ...)
{
    va_list Args;

    if (Status)
        return;
    Status = 2;
    va_start(Args, Format);
    _vsnprintf(Message, sizeof(Message) - 1, Format, Args);
    va_end(Args);
}

bool Test::Check(HRESULT Hr, const char *What)
{
    if (Status)
        return false;
    if (SUCCEEDED(Hr))
        return true;
    Error = Hr;
    Fail("%s returned 0x%08lx", What, (ULONG)Hr);
    return false;
}

template <class T> T *Test::Keep(T *Object)
{
    if (Object == NULL)
        return NULL;
    if (ObjectCount == ARRAYSIZE(Objects))
    {
        Object->Release();
        Fail("test bug: too many objects");
        return NULL;
    }
    Objects[ObjectCount++] = Object;
    return Object;
}

void Test::Own(IUnknown *Object)
{
    Keep(Object);
}

void *Test::Memory(size_t Bytes)
{
    void *Block = calloc(1, Bytes);

    if (Block == NULL || BlockCount == ARRAYSIZE(Blocks))
    {
        Print("FATAL: out of memory");
        ExitProcess(2);
    }
    Blocks[BlockCount++] = Block;
    return Block;
}

Pixels Test::Image(UINT Fill)
{
    Pixels Result = {W, H, (UINT *)Memory(W * H * sizeof(UINT))};

    Result.Rect(0, 0, W, H, Fill);
    return Result;
}

/* --------------------------------------------------------------- objects -- */

ID3DBlob *Test::Compile(const char *Profile, const char *Source, const D3D_SHADER_MACRO *Macros)
{
    D3D_SHADER_MACRO All[16] = {};
    char Width[16], Height[16];
    size_t PreludeLength = strlen(Prelude), Length = strlen(Source);
    ID3DBlob *Code = NULL, *Errors = NULL;
    UINT Count = 0;
    HRESULT Hr;

    if (Bad())
        return NULL;
    sprintf(Width, "%u.0", W);
    sprintf(Height, "%u.0", H);
    All[Count].Name = "W";
    All[Count++].Definition = Width;
    All[Count].Name = "H";
    All[Count++].Definition = Height;
    for (; Macros && Macros->Name; ++Macros)
        All[Count++] = *Macros;

    char *Text = (char *)Memory(PreludeLength + Length + 1);
    memcpy(Text, Prelude, PreludeLength);
    memcpy(Text + PreludeLength, Source, Length);
    Hr = CompileShader(Text, PreludeLength + Length, NULL, All, NULL, "main", Profile, 0, 0, &Code, &Errors);
    if (FAILED(Hr))
    {
        Fail("D3DCompile %s returned 0x%08lx: %.400s", Profile, (ULONG)Hr,
             Errors ? (const char *)Errors->GetBufferPointer() : "");
        Code = NULL;
    }
    if (Errors)
        Errors->Release();
    return Keep(Code);
}

ID3D11VertexShader *Test::Vs(ID3DBlob *Code)
{
    ID3D11VertexShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateVertexShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreateVertexShader"))
        return NULL;
    Ctx->VSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11GeometryShader *Test::Gs(const char *Source, const D3D_SHADER_MACRO *Macros, const char *Profile)
{
    ID3DBlob *Code = Compile(Profile, Source, Macros);
    ID3D11GeometryShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateGeometryShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreateGeometryShader"))
        return NULL;
    Ctx->GSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

/* Below feature level 11 stream 0 is the rasterized one; no PS means no raster. */
ID3D11GeometryShader *Test::Gs(ID3DBlob *Code, const D3D11_SO_DECLARATION_ENTRY *Entries, UINT Count,
                               const UINT *Strides, UINT StrideCount)
{
    ID3D11GeometryShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateGeometryShaderWithStreamOutput(Code->GetBufferPointer(), Code->GetBufferSize(),
                            Entries, Count, Strides, StrideCount, 0, NULL, &Shader),
                        "CreateGeometryShaderWithStreamOutput"))
        return NULL;
    Ctx->GSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11HullShader *Test::Hs(const char *Source, const D3D_SHADER_MACRO *Macros)
{
    ID3DBlob *Code = Compile("hs_5_0", Source, Macros);
    ID3D11HullShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateHullShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreateHullShader"))
        return NULL;
    Ctx->HSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11DomainShader *Test::Ds(ID3DBlob *Code)
{
    ID3D11DomainShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateDomainShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreateDomainShader"))
        return NULL;
    Ctx->DSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11PixelShader *Test::Ps(const char *Source, const char *Profile)
{
    ID3DBlob *Code = Compile(Profile, Source);
    ID3D11PixelShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreatePixelShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreatePixelShader"))
        return NULL;
    Ctx->PSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11ComputeShader *Test::Cs(const char *Source, const D3D_SHADER_MACRO *Macros)
{
    ID3DBlob *Code = Compile("cs_5_0", Source, Macros);
    ID3D11ComputeShader *Shader = NULL;

    if (Bad() || !Check(Dev->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader),
                        "CreateComputeShader"))
        return NULL;
    Ctx->CSSetShader(Shader, NULL, 0);
    return Keep(Shader);
}

ID3D11InputLayout *Test::Layout(const D3D11_INPUT_ELEMENT_DESC *Elements, UINT Count, ID3DBlob *Code)
{
    ID3D11InputLayout *Result = NULL;

    if (Bad() || !Check(Dev->CreateInputLayout(Elements, Count, Code->GetBufferPointer(), Code->GetBufferSize(),
                                               &Result), "CreateInputLayout"))
        return NULL;
    Ctx->IASetInputLayout(Result);
    return Keep(Result);
}

ID3D11Buffer *Test::Buffer(UINT Bind, const void *Bytes, UINT Size, UINT Misc, UINT Stride)
{
    D3D11_BUFFER_DESC Desc = {};
    D3D11_SUBRESOURCE_DATA Initial = {};
    ID3D11Buffer *Result = NULL;

    if (Bad())
        return NULL;
    Desc.ByteWidth = Size;
    Desc.BindFlags = Bind;
    Desc.MiscFlags = Misc;
    Desc.StructureByteStride = Stride;
    Initial.pSysMem = Bytes;
    if (!Check(Dev->CreateBuffer(&Desc, &Initial, &Result), "CreateBuffer"))
        return NULL;
    return Keep(Result);
}

ID3D11Buffer *Test::FilledBuffer(UINT Bind, UINT Bytes, UINT Misc, UINT Stride)
{
    UINT *Words = (UINT *)Memory(Bytes);

    for (UINT i = 0; i < Bytes / 4; ++i)
        Words[i] = FILL;
    return Buffer(Bind, Words, Bytes, Misc, Stride);
}

ID3D11Texture2D *Test::Texture(DXGI_FORMAT Format, UINT Width, UINT Height, UINT Slices, UINT Bind,
                               const void *Bytes, UINT Pitch)
{
    D3D11_TEXTURE2D_DESC Desc = {};
    D3D11_SUBRESOURCE_DATA Initial[16] = {};
    ID3D11Texture2D *Result = NULL;

    if (Bad())
        return NULL;
    Desc.Width = Width;
    Desc.Height = Height;
    Desc.MipLevels = 1;
    Desc.ArraySize = Slices;
    Desc.Format = Format;
    Desc.SampleDesc.Count = 1;
    Desc.BindFlags = Bind;
    for (UINT i = 0; Bytes && i < Slices; ++i)
    {
        Initial[i].pSysMem = (const BYTE *)Bytes + i * Pitch * Height;
        Initial[i].SysMemPitch = Pitch;
    }
    if (!Check(Dev->CreateTexture2D(&Desc, Bytes ? Initial : NULL, &Result), "CreateTexture2D"))
        return NULL;
    return Keep(Result);
}

ID3D11Texture2D *Test::Mips(DXGI_FORMAT Format, UINT Width, UINT Height, UINT Levels, UINT Slices, UINT Bind,
                            UINT Misc, const D3D11_SUBRESOURCE_DATA *Initial)
{
    const D3D11_TEXTURE2D_DESC Desc =
        {Width, Height, Levels, Slices, Format, {1, 0}, D3D11_USAGE_DEFAULT, Bind, 0, Misc};
    ID3D11Texture2D *Result = NULL;

    if (Bad() || !Check(Dev->CreateTexture2D(&Desc, Initial, &Result), "CreateTexture2D"))
        return NULL;
    return Keep(Result);
}

ID3D11Texture1D *Test::Texture1d(const D3D11_TEXTURE1D_DESC &Desc, const D3D11_SUBRESOURCE_DATA *Initial)
{
    ID3D11Texture1D *Result = NULL;

    if (Bad() || !Check(Dev->CreateTexture1D(&Desc, Initial, &Result), "CreateTexture1D"))
        return NULL;
    return Keep(Result);
}

ID3D11Texture3D *Test::Texture3d(const D3D11_TEXTURE3D_DESC &Desc, const D3D11_SUBRESOURCE_DATA *Initial)
{
    ID3D11Texture3D *Result = NULL;

    if (Bad() || !Check(Dev->CreateTexture3D(&Desc, Initial, &Result), "CreateTexture3D"))
        return NULL;
    return Keep(Result);
}

ID3D11ShaderResourceView *Test::Srv(ID3D11Resource *Resource, const D3D11_SHADER_RESOURCE_VIEW_DESC *Desc)
{
    ID3D11ShaderResourceView *Result = NULL;

    if (Bad() || !Check(Dev->CreateShaderResourceView(Resource, Desc, &Result), "CreateShaderResourceView"))
        return NULL;
    return Keep(Result);
}

ID3D11ShaderResourceView *Test::BufferSrv(const void *Bytes, UINT Size, DXGI_FORMAT Format, UINT Elements)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC Desc = {};

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    Desc.Buffer.NumElements = Elements;
    return Srv(Buffer(D3D11_BIND_SHADER_RESOURCE, Bytes, Size), &Desc);
}

ID3D11UnorderedAccessView *Test::BufferUav(ID3D11Buffer *Buffer, DXGI_FORMAT Format, UINT Elements, UINT Flags)
{
    D3D11_UNORDERED_ACCESS_VIEW_DESC Desc = {};
    ID3D11UnorderedAccessView *Result = NULL;

    Desc.Format = Format;
    Desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    Desc.Buffer.NumElements = Elements;
    Desc.Buffer.Flags = Flags;
    if (Bad() || !Check(Dev->CreateUnorderedAccessView(Buffer, &Desc, &Result), "CreateUnorderedAccessView"))
        return NULL;
    return Keep(Result);
}

ID3D11UnorderedAccessView *Test::Uav(ID3D11Resource *Resource, const D3D11_UNORDERED_ACCESS_VIEW_DESC *Desc)
{
    ID3D11UnorderedAccessView *Result = NULL;

    if (Bad() || !Check(Dev->CreateUnorderedAccessView(Resource, Desc, &Result), "CreateUnorderedAccessView"))
        return NULL;
    return Keep(Result);
}

ID3D11RenderTargetView *Test::Rtv(ID3D11Texture2D *Texture)
{
    ID3D11RenderTargetView *Result = NULL;

    if (Bad() || !Check(Dev->CreateRenderTargetView(Texture, NULL, &Result), "CreateRenderTargetView"))
        return NULL;
    return Keep(Result);
}

ID3D11DepthStencilView *Test::Dsv(ID3D11Texture2D *Texture)
{
    ID3D11DepthStencilView *Result = NULL;

    if (Bad() || !Check(Dev->CreateDepthStencilView(Texture, NULL, &Result), "CreateDepthStencilView"))
        return NULL;
    return Keep(Result);
}

ID3D11SamplerState *Test::Sampler(D3D11_FILTER Filter)
{
    D3D11_SAMPLER_DESC Desc = {};
    ID3D11SamplerState *Result = NULL;

    Desc.Filter = Filter;
    Desc.AddressU = Desc.AddressV = Desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    Desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    Desc.MaxLOD = D3D11_FLOAT32_MAX;
    if (Bad() || !Check(Dev->CreateSamplerState(&Desc, &Result), "CreateSamplerState"))
        return NULL;
    return Keep(Result);
}

ID3D11Query *Test::Query(D3D11_QUERY Type)
{
    D3D11_QUERY_DESC Desc = {Type, 0};
    ID3D11Query *Result = NULL;

    if (Bad() || !Check(Dev->CreateQuery(&Desc, &Result), "CreateQuery"))
        return NULL;
    return Keep(Result);
}

void Test::Targets(UINT Width, UINT Height, UINT Count, UINT Slices)
{
    float Clear[4];

    W = Width;
    H = Height;
    for (UINT i = 0; i < 4; ++i)
        Clear[i] = (float)((CLEAR >> (i * 8)) & 0xff) / 255.0f;
    for (UINT i = 0; i < Count && !Bad(); ++i)
    {
        Color[i] = Texture(DXGI_FORMAT_R8G8B8A8_UNORM, Width, Height, Slices, D3D11_BIND_RENDER_TARGET);
        ColorView[i] = Rtv(Color[i]);
        if (!Bad())
            Ctx->ClearRenderTargetView(ColorView[i], Clear);
    }
    if (Bad())
        return;
    Ctx->OMSetRenderTargets(Count, ColorView, NULL);
    Viewport(0, 0, (float)Width, (float)Height);
}

void Test::Viewport(float x, float y, float w, float h)
{
    D3D11_VIEWPORT Value = {x, y, w, h, 0.0f, 1.0f};

    Ctx->RSSetViewports(1, &Value);
}

void Test::Cull(D3D11_CULL_MODE Mode, bool Scissor)
{
    D3D11_RASTERIZER_DESC Desc = {};
    ID3D11RasterizerState *State = NULL;

    Desc.FillMode = D3D11_FILL_SOLID;
    Desc.CullMode = Mode;
    Desc.DepthClipEnable = TRUE;
    Desc.ScissorEnable = Scissor;
    if (Bad() || !Check(Dev->CreateRasterizerState(&Desc, &State), "CreateRasterizerState"))
        return;
    Ctx->RSSetState(State);
    Keep(State);
}

void Test::Ids(ID3DBlob *Code, const UINT *Values, UINT Count)
{
    static const D3D11_INPUT_ELEMENT_DESC Element =
        {"ID", 0, DXGI_FORMAT_R32_UINT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
    const UINT Stride = sizeof(UINT), Offset = 0;
    ID3D11Buffer *Vertices = Buffer(D3D11_BIND_VERTEX_BUFFER, Values, Count * sizeof(UINT));

    Layout(&Element, 1, Code);
    if (!Bad())
        Ctx->IASetVertexBuffers(0, 1, &Vertices, &Stride, &Offset);
}

/* -------------------------------------------------------------- readback -- */

bool Test::Data(ID3D11Query *Object, void *Result, UINT Bytes)
{
    DWORD Start = GetTickCount();
    HRESULT Hr;

    if (Bad())
        return false;
    Ctx->Flush();
    while ((Hr = Ctx->GetData(Object, Result, Bytes, 0)) == S_FALSE)
    {
        if (GetTickCount() - Start > GpuTimeout)
        {
            Error = DXGI_ERROR_DEVICE_HUNG;
            Fail("GPU timeout: no query result after %u s (device state 0x%08lx)", GpuTimeout / 1000,
                 (ULONG)Dev->GetDeviceRemovedReason());
            return false;
        }
        Sleep(1);
    }
    if (FAILED(Hr))
    {
        /* 2 s, the timeout of the kernel, or more: a hang. Next to nothing: refused commands. */
        Error = Hr;
        Fail("GetData returned 0x%08lx after %lu ms (device state 0x%08lx)", (ULONG)Hr,
             GetTickCount() - Start, (ULONG)Dev->GetDeviceRemovedReason());
        return false;
    }
    return true;
}

bool Test::WaitIdle()
{
    ID3D11Query *Event = Query(D3D11_QUERY_EVENT);
    BOOL Done = FALSE;

    if (Bad())
        return false;
    Ctx->End(Event);
    return Data(Event, &Done, sizeof(Done)) &&
           Check(Dev->GetDeviceRemovedReason(), "GetDeviceRemovedReason");
}

const UINT *Test::ReadBuffer(ID3D11Buffer *Source, UINT Bytes)
{
    D3D11_BUFFER_DESC Desc = {};
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    ID3D11Buffer *Staging = NULL;

    if (Bad())
        return NULL;
    Desc.ByteWidth = Bytes;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (!Check(Dev->CreateBuffer(&Desc, NULL, &Staging), "CreateBuffer (staging)"))
        return NULL;
    Keep(Staging);
    Ctx->CopyResource(Staging, Source);
    if (!WaitIdle() || !Check(Ctx->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped), "Map (buffer)"))
        return NULL;
    UINT *Copy = (UINT *)Memory(Bytes);
    memcpy(Copy, Mapped.pData, Bytes);
    Ctx->Unmap(Staging, 0);
    return Copy;
}

const void *Test::ReadTexels(ID3D11Resource *Source, UINT Subresource, UINT Width, UINT Height, UINT Depth,
                             UINT TexelBytes)
{
    D3D11_RESOURCE_DIMENSION Dimension;
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    ID3D11Resource *Staging = NULL;

    if (Bad())
        return NULL;
    Source->GetType(&Dimension);
    if (Dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D)
    {
        D3D11_TEXTURE1D_DESC Desc;
        ((ID3D11Texture1D *)Source)->GetDesc(&Desc);
        const D3D11_TEXTURE1D_DESC Copy =
            {Width, 1, 1, Desc.Format, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        Staging = Texture1d(Copy);
    }
    else if (Dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D)
    {
        D3D11_TEXTURE2D_DESC Desc;
        ID3D11Texture2D *Texture = NULL;
        ((ID3D11Texture2D *)Source)->GetDesc(&Desc);
        const D3D11_TEXTURE2D_DESC Copy =
            {Width, Height, 1, 1, Desc.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        if (Check(Dev->CreateTexture2D(&Copy, NULL, &Texture), "CreateTexture2D (staging)"))
            Staging = Keep(Texture);
    }
    else
    {
        D3D11_TEXTURE3D_DESC Desc;
        ((ID3D11Texture3D *)Source)->GetDesc(&Desc);
        const D3D11_TEXTURE3D_DESC Copy =
            {Width, Height, Depth, 1, Desc.Format, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        Staging = Texture3d(Copy);
    }
    if (Bad())
        return NULL;
    Ctx->CopySubresourceRegion(Staging, 0, 0, 0, 0, Source, Subresource, NULL);
    if (!WaitIdle() || !Check(Ctx->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped), "Map (texture)"))
        return NULL;
    BYTE *Result = (BYTE *)Memory(Width * Height * Depth * TexelBytes);
    for (UINT z = 0; z < Depth; ++z)
        for (UINT y = 0; y < Height; ++y)
            memcpy(Result + (z * Height + y) * Width * TexelBytes,
                   (const BYTE *)Mapped.pData + z * Mapped.DepthPitch + y * Mapped.RowPitch, Width * TexelBytes);
    Ctx->Unmap(Staging, 0);
    return Result;
}

Pixels Test::ReadTexture(ID3D11Texture2D *Source, UINT Slice)
{
    D3D11_TEXTURE2D_DESC Desc;
    D3D11_MAPPED_SUBRESOURCE Mapped = {};
    ID3D11Texture2D *Staging = NULL;
    Pixels Result = {};

    if (Bad())
        return Result;
    Source->GetDesc(&Desc);
    Desc.ArraySize = 1;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (!Check(Dev->CreateTexture2D(&Desc, NULL, &Staging), "CreateTexture2D (staging)"))
        return Result;
    Keep(Staging);
    Ctx->CopySubresourceRegion(Staging, 0, 0, 0, 0, Source, Slice, NULL);
    if (!WaitIdle() || !Check(Ctx->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped), "Map (texture)"))
        return Result;
    Result.Width = Desc.Width;
    Result.Height = Desc.Height;
    Result.Data = (UINT *)Memory(Desc.Width * Desc.Height * sizeof(UINT));
    for (UINT y = 0; y < Desc.Height; ++y)
        memcpy(Result.Data + y * Desc.Width, (const BYTE *)Mapped.pData + y * Mapped.RowPitch,
               Desc.Width * sizeof(UINT));
    Ctx->Unmap(Staging, 0);
    return Result;
}

void Test::Expect(const Pixels &Expected, UINT Index, UINT Slice)
{
    Pixels Got = ReadTexture(Target(Index), Slice);
    UINT Wrong = 0, Drawn = 0, FirstX = 0, FirstY = 0;

    if (Bad())
        return;
    for (UINT y = 0; y < Got.Height; ++y)
    {
        for (UINT x = 0; x < Got.Width; ++x)
        {
            UINT Pixel = Got.At(x, y);
            Drawn += Pixel != CLEAR;
            if (Pixel == ((Pixels &)Expected).At(x, y))
                continue;
            if (Wrong++ == 0)
            {
                FirstX = x;
                FirstY = y;
            }
        }
    }
    if (Wrong)
        Fail("target %u slice %u: %u of %u pixels wrong, first at (%u,%u): got %08x, expected %08x%s",
             Index, Slice, Wrong, Got.Width * Got.Height, FirstX, FirstY, Got.At(FirstX, FirstY),
             ((Pixels &)Expected).At(FirstX, FirstY),
             Drawn ? "" : "; target still clear, so nothing was drawn");
}

void Test::ExpectWords(const char *What, ID3D11Buffer *Source, const UINT *Expected, UINT Count)
{
    const UINT *Got = ReadBuffer(Source, Count * sizeof(UINT));
    UINT Wrong = 0, Written = 0, First = 0;

    if (Bad())
        return;
    for (UINT i = 0; i < Count; ++i)
    {
        Written += Got[i] != FILL;
        if (Got[i] != Expected[i] && Wrong++ == 0)
            First = i;
    }
    if (Wrong)
        Fail("%s: %u of %u DWORDs wrong, first at DWORD %u: got %08x, expected %08x%s",
             What, Wrong, Count, First, Got[First], Expected[First],
             Written ? "" : "; buffer untouched, so nothing was written");
}

/* ---------------------------------------------------------------- runner -- */

struct Options
{
    D3D_DRIVER_TYPE Type;
    D3D_FEATURE_LEVEL Level;
    bool Debug, List, NoGateInfo;
    const char *Names[64], *Skipped[64];
    UINT NameCount, SkippedCount;
};

static const struct
{
    const char *Name;
    const Case *Cases;
    const UINT *Count;
    D3D_FEATURE_LEVEL Level;    /* 0: what -fl says, or the default */
} Suites[] =
{
    {"gs", GeometryCases, &GeometryCaseCount, (D3D_FEATURE_LEVEL)0},
    {"so", StreamOutputCases, &StreamOutputCaseCount, (D3D_FEATURE_LEVEL)0},
    {"srv", SrvCases, &SrvCaseCount, (D3D_FEATURE_LEVEL)0},
    {"formats", FormatCases, &FormatCaseCount, (D3D_FEATURE_LEVEL)0},
    {"mips", MipCases, &MipCaseCount, (D3D_FEATURE_LEVEL)0},
    {"limits", LimitCases, &LimitCaseCount, (D3D_FEATURE_LEVEL)0},
    {"msaa", MsaaCases, &MsaaCaseCount, (D3D_FEATURE_LEVEL)0},
    {"queries", QueryCases, &QueryCaseCount, (D3D_FEATURE_LEVEL)0},
    /* Only the suites with 11_0 here need it. The others stay on 10_1 when the driver reports it,
     * so that their results can be compared with earlier runs. */
    {"tess", TessellationCases, &TessellationCaseCount, D3D_FEATURE_LEVEL_11_0},
    {"cs", ComputeCases, &ComputeCaseCount, D3D_FEATURE_LEVEL_11_0},
    {"fl11", FeatureLevelCases, &FeatureLevelCaseCount, D3D_FEATURE_LEVEL_11_0},
    {"omuav", OmUavCases, &OmUavCaseCount, D3D_FEATURE_LEVEL_11_0},
    {"formats", FormatUavCases, &FormatUavCaseCount, D3D_FEATURE_LEVEL_11_0},
};

static HRESULT NewDevice(const Options &Options, D3D_FEATURE_LEVEL Level, ID3D11Device **Device,
                         ID3D11DeviceContext **Context)
{
    static const D3D_FEATURE_LEVEL Default[] = {D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL Got;

    if (!Level)
        Level = Options.Level;
    return CreateDevice(NULL, Options.Type, NULL, Options.Debug ? D3D11_CREATE_DEVICE_DEBUG : 0,
                        Level ? &Level : Default, Level ? 1 : ARRAYSIZE(Default),
                        D3D11_SDK_VERSION, Device, &Got, Context);
}

static void DescribeDevice(ID3D11Device *Device)
{
    static const char *const Modules[] = {"ps4d3d11.dll", "d3d11.dll", "d3dcompiler_47.dll"};
    IDXGIDevice *Dxgi = NULL;
    IDXGIAdapter *Adapter = NULL;
    DXGI_ADAPTER_DESC Desc;

    if (SUCCEEDED(Device->QueryInterface(__uuidof(IDXGIDevice), (void **)&Dxgi)))
    {
        if (SUCCEEDED(Dxgi->GetAdapter(&Adapter)))
        {
            if (SUCCEEDED(Adapter->GetDesc(&Desc)))
                Print("Adapter: %ls (%04x:%04x)", Desc.Description, Desc.VendorId, Desc.DeviceId);
            Adapter->Release();
        }
        Dxgi->Release();
    }
    Print("Feature level: 0x%x (tess, cs, fl11 and omuav cases: 0xb000)", Device->GetFeatureLevel());
    for (UINT i = 0; i < ARRAYSIZE(Modules); ++i)
    {
        char Path[MAX_PATH] = "";
        HMODULE Module = GetModuleHandleA(Modules[i]);
        WIN32_FILE_ATTRIBUTE_DATA File = {};

        if (Module && GetModuleFileNameA(Module, Path, sizeof(Path)))
            GetFileAttributesExA(Path, GetFileExInfoStandard, &File);
        Print("  %s: %s, %lu bytes", Modules[i], Module ? Path : "not loaded", File.nFileSizeLow);
    }
}

static bool Matches(const char *Pattern, const char *Suite, const char *Name)
{
    size_t Length = strlen(Pattern);

    if (Length && Pattern[Length - 1] == '*')
        return strncmp(Pattern, Name, Length - 1) == 0;
    return strcmp(Pattern, Name) == 0 || strcmp(Pattern, Suite) == 0;
}

static bool Selected(const Options &Options, const char *Suite, const char *Name)
{
    bool Result = Options.NameCount == 0;

    for (UINT i = 0; i < Options.NameCount; ++i)
        Result = Result || Matches(Options.Names[i], Suite, Name);
    for (UINT i = 0; i < Options.SkippedCount; ++i)
        Result = Result && !Matches(Options.Skipped[i], Suite, Name);
    return Result;
}

/* Only for checking the tests themselves with the SDK layers of Windows. */
static void CheckDebugMessages(Test &Test, ID3D11Device *Device)
{
    ID3D11InfoQueue *Queue = NULL;

    if (FAILED(Device->QueryInterface(__uuidof(ID3D11InfoQueue), (void **)&Queue)))
        return;
    for (UINT64 i = 0; i < Queue->GetNumStoredMessages(); ++i)
    {
        SIZE_T Bytes = 0;
        Queue->GetMessage(i, NULL, &Bytes);
        D3D11_MESSAGE *Message = (D3D11_MESSAGE *)Test.Memory(Bytes);
        if (SUCCEEDED(Queue->GetMessage(i, Message, &Bytes)) && Message->Severity <= D3D11_MESSAGE_SEVERITY_ERROR)
            Test.Fail("debug layer: %.500s", Message->pDescription);
    }
    Queue->Release();
}

static void GateList(UINT Gates, char *Text, size_t Size)
{
    Text[0] = 0;
    for (UINT i = 0; i < GATE_COUNT; ++i)
    {
        if (!(Gates & (1U << i)) || strlen(Text) + strlen(GateNames[i]) + 2 > Size)
            continue;
        if (Text[0])
            strcat(Text, " ");
        strcat(Text, GateNames[i]);
    }
}

/* Return 0 for a pass, 1 for a failure and 2 for a skip. */
static UINT RunCase(const Options &Options, const Case &Case, D3D_FEATURE_LEVEL Level, UINT Gates, bool *Hung)
{
    static Test Test;
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    DWORD Start = GetTickCount();
    char Missing[256];
    HRESULT Hr;
    UINT Result;

    Print("RUN  %s", Case.Name);
    CaseStart = (LONG)Start;
    CaseName = Case.Name;
    GateList(Case.Gates & ~Gates, Missing, sizeof(Missing));
    /* The other cases test what an ordinary application gets. */
    SetEnvironmentVariableA("PS4_D3D11_PREDICATION", Case.Gates & OPT_IN ? "1" : NULL);
    SetEnvironmentVariableA("PS4_D3D11_QUERY_SAMPLES", Case.Gates & OPT_IN ? "1" : NULL);
    Hr = NewDevice(Options, Level, &Device, &Context);
    if (FAILED(Hr))
    {
        CaseName = NULL;
        if (Case.Gates & ~Gates & GATE_FL11)
        {
            Print("SKIP %s: hr=0x%08lx, driver gate off: %s (no feature level 11_0 device)", Case.Name,
                  (ULONG)Hr, Missing);
            return 2;
        }
        Print("FAIL %s: D3D11CreateDevice returned 0x%08lx", Case.Name, (ULONG)Hr);
        return 1;
    }
    if (Test.Begin(Device, Context))
        Case.Run(Test);
    if (!Test.Bad())
        Test.Check(Device->GetDeviceRemovedReason(), "GetDeviceRemovedReason");
    if (Options.Debug)
        CheckDebugMessages(Test, Device);
    *Hung = Test.Error == DXGI_ERROR_DEVICE_HUNG;

    Result = Test.Status;
    if (Result == 1 && Missing[0] && !*Hung)
    {
        /* The driver refuses these draws by design. */
        Result = 2;
        Print("SKIP %s: hr=0x%08lx, driver gate off: %s (%s)", Case.Name,
              (ULONG)(Test.Error ? Test.Error : E_NOTIMPL), Missing, Test.Message);
    }
    else if (Result == 2)
        Print("SKIP %s: %s", Case.Name, Test.Message);
    else if (Result == 1)
        Print("FAIL %s: %s", Case.Name, Test.Message);
    else
        Print("PASS %s (%lu ms)", Case.Name, GetTickCount() - Start);
    Test.End();
    Context->Release();
    Device->Release();
    CaseName = NULL;
    return Result;
}

static void Usage(void)
{
    puts("ps4d3d11test [options] [case | suite | prefix*]...\n"
         "Without names every case runs. Suites: gs, so, srv, formats, mips, limits, msaa, queries, tess, cs, fl11,\n"
         "omuav.\n"
         "  -list             list the cases\n"
         "  -skip NAME        leave out a case, suite or prefix*\n"
         "  -gates            show which driver paths are open\n"
         "  -gates on         open them for the next boot only (administrator)\n"
         "  -gates off        close them again\n"
         "  -warp, -ref       software device, to check the tests themselves\n"
         "  -debug            create a debug device and fail on its errors\n"
         "  -fl 10_0|10_1|11_0  default 10_1; the tess, cs, fl11 and omuav cases use 11_0\n"
         "  -timeout SECONDS  limit for one case (default 60)\n"
         "  -log FILE         default C:\\PS4-Tests\\ps4d3d11test-" ARCH ".log\n"
         "Exit code: 0 no failure, 1 failures, 2 cannot run, 3 hang.");
}

static bool OpenLog(const char *Name, char *Path, size_t Size)
{
    char Drive[MAX_PATH] = "C:";

    if (Name)
        _snprintf(Path, Size - 1, "%s", Name);
    else
    {
        GetEnvironmentVariableA("SystemDrive", Drive, sizeof(Drive));
        _snprintf(Path, Size - 1, "%s\\PS4-Tests", Drive);
        CreateDirectoryA(Path, NULL);
        _snprintf(Path, Size - 1, "%s\\PS4-Tests\\ps4d3d11test-" ARCH ".log", Drive);
    }
    /* Appending keeps the log of a run that hung. */
    Log = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    if (Log == INVALID_HANDLE_VALUE && !Name)
    {
        char Temp[MAX_PATH] = "";
        GetTempPathA(sizeof(Temp), Temp);
        _snprintf(Path, Size - 1, "%sps4d3d11test-" ARCH ".log", Temp);
        Log = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                          FILE_ATTRIBUTE_NORMAL, NULL);
    }
    return Log != INVALID_HANDLE_VALUE;
}

static int Run(int argc, char **argv)
{
    static Options Options;
    static char LogPath[2 * MAX_PATH];
    const char *LogName = NULL;
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    HMODULE D3d11, Compiler;
    UINT Count[3] = {}, Gates = GATE_ALL, Hangs = 0;
    SYSTEMTIME Now;
    char Text[256];
    HRESULT Hr;

    Options.Type = D3D_DRIVER_TYPE_HARDWARE;
    for (int i = 1; i < argc; ++i)
    {
        const char *Value = i + 1 < argc ? argv[i + 1] : NULL;

        if (argv[i][0] != '-' && argv[i][0] != '/')
        {
            if (Options.NameCount < ARRAYSIZE(Options.Names))
                Options.Names[Options.NameCount++] = argv[i];
        }
        else if (!strcmp(argv[i] + 1, "list"))
            Options.List = true;
        else if (!strcmp(argv[i] + 1, "warp"))
            Options.Type = D3D_DRIVER_TYPE_WARP;
        else if (!strcmp(argv[i] + 1, "ref"))
            Options.Type = D3D_DRIVER_TYPE_REFERENCE;
        else if (!strcmp(argv[i] + 1, "debug"))
            Options.Debug = true;
        else if (!strcmp(argv[i] + 1, "gates") && (!Value || !strcmp(Value, "on") || !strcmp(Value, "off")))
        {
            OpenLog(LogName, LogPath, sizeof(LogPath));
            return GateCommand(Value);
        }
        else if (!strcmp(argv[i] + 1, "skip") && Value && Options.SkippedCount < ARRAYSIZE(Options.Skipped))
            Options.Skipped[Options.SkippedCount++] = argv[++i];
        else if (!strcmp(argv[i] + 1, "log") && Value)
            LogName = argv[++i];
        else if (!strcmp(argv[i] + 1, "timeout") && Value && atoi(Value) > 0)
            WatchdogLimit = atoi(argv[++i]) * 1000;
        else if (!strcmp(argv[i] + 1, "fl") && Value && !strcmp(Value, "10_0") && ++i)
            Options.Level = D3D_FEATURE_LEVEL_10_0;
        else if (!strcmp(argv[i] + 1, "fl") && Value && !strcmp(Value, "10_1") && ++i)
            Options.Level = D3D_FEATURE_LEVEL_10_1;
        else if (!strcmp(argv[i] + 1, "fl") && Value && !strcmp(Value, "11_0") && ++i)
            Options.Level = D3D_FEATURE_LEVEL_11_0;
        else
        {
            Usage();
            return strcmp(argv[i] + 1, "?") && strcmp(argv[i] + 1, "help") ? 2 : 0;
        }
    }
    if (Options.List)
    {
        for (UINT s = 0; s < ARRAYSIZE(Suites); ++s)
            for (UINT i = 0; i < *Suites[s].Count; ++i)
                printf("%-6s %-30s %s\n", Suites[s].Name, Suites[s].Cases[i].Name, Suites[s].Cases[i].What);
        return 0;
    }

    bool HaveLog = OpenLog(LogName, LogPath, sizeof(LogPath));
    GetLocalTime(&Now);
    Print("=== ps4d3d11test " ARCH ", %04u-%02u-%02u %02u:%02u:%02u ===",
          Now.wYear, Now.wMonth, Now.wDay, Now.wHour, Now.wMinute, Now.wSecond);
    if (HaveLog)
        Print("Log: %s", LogPath);
    else
        Print("Log: cannot write %s (error %lu)", LogPath, GetLastError());

    /* With GfxFeatureLevel11Test the driver reports feature level 11_0 to a process that
     * asks for it. The level of the other devices does not change. */
    SetEnvironmentVariableA("PS4_D3D11_FL11", "1");
    /* Without these the driver reports 4 and 8 samples only for two formats. */
    SetEnvironmentVariableA("PS4_D3D11_MSAA", "1");
    SetEnvironmentVariableA("PS4_D3D11_MSAA_SRGB", "1");
    SetEnvironmentVariableA("PS4_D3D11_MSAA_INTEGER", "1");
    D3d11 = LoadLibraryA("d3d11.dll");
    Compiler = LoadLibraryA("d3dcompiler_47.dll");
    CreateDevice = D3d11 ? (CREATE_DEVICE)(void *)GetProcAddress(D3d11, "D3D11CreateDevice") : NULL;
    CompileShader = Compiler ? (COMPILE)(void *)GetProcAddress(Compiler, "D3DCompile") : NULL;
    if (!CreateDevice || !CompileShader)
    {
        Print("FATAL: %s is missing", CreateDevice ? "d3dcompiler_47.dll" : "d3d11.dll");
        return 2;
    }

    CaseStart = (LONG)GetTickCount();
    CaseName = "(device creation)";
    CloseHandle(CreateThread(NULL, 0, Watchdog, NULL, 0, NULL));
    Hr = NewDevice(Options, (D3D_FEATURE_LEVEL)0, &Device, &Context);
    CaseName = NULL;
    if (FAILED(Hr))
    {
        Print("FATAL: D3D11CreateDevice returned 0x%08lx", (ULONG)Hr);
        return 2;
    }
    DescribeDevice(Device);
    if (Options.Type == D3D_DRIVER_TYPE_HARDWARE && GetModuleHandleA("ps4d3d11.dll"))
    {
        if (!QueryGates(Device, &Gates))
            Print("Driver gates: ps4gpu.sys did not answer; every mismatch counts as a failure");
        else
        {
            GateList(Gates, Text, sizeof(Text));
            Print("Driver gates open: %s", Text[0] ? Text : "none");
            GateList(~Gates, Text, sizeof(Text));
            if (Text[0])
                Print("Driver gates off: %s (see -gates)", Text);
        }
    }
    else
        Print("Not the PS4 driver: gates do not apply");
    Context->Release();
    Device->Release();

    for (UINT s = 0; s < ARRAYSIZE(Suites) && Hangs < 2; ++s)
    {
        for (UINT i = 0; i < *Suites[s].Count && Hangs < 2; ++i)
        {
            bool Hung = false;

            if (!Selected(Options, Suites[s].Name, Suites[s].Cases[i].Name))
                continue;
            ++Count[RunCase(Options, Suites[s].Cases[i], Suites[s].Level, Gates, &Hung)];
            Hangs += Hung;
        }
    }
    if (Hangs == 2)
        Print("Stopped after two GPU timeouts");
    Print("SUMMARY %s: %u passed, %u failed, %u skipped",
          Count[1] ? "FAIL" : Count[0] ? "OK" : "NOTHING PASSED", Count[0], Count[1], Count[2]);
    if (Count[0] + Count[1] + Count[2] == 0)
    {
        Print("No such case; see -list");
        return 2;
    }
    return Count[1] ? 1 : 0;
}

int main(int argc, char **argv)
{
    DWORD Processes[2];
    int Result = Run(argc, argv);

    /* Started from Explorer: keep the window until the results were read. */
    if (GetConsoleProcessList(Processes, ARRAYSIZE(Processes)) == 1)
    {
        puts("Press Enter to close this window.");
        getchar();
    }
    return Result;
}
