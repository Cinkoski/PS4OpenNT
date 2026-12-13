/* SPDX-License-Identifier: GPL-3.0-or-later
 * Exercise cube faces and volume slices through the native D3D11 runtime. */
#include <apitest.h>
#include <initguid.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdio.h>
#include "virtio3d.h"

static const char fullscreen_vs[] = "float4 main(uint id : SV_VertexID) : SV_Position {"
        "return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);}";

static bool MatchesUnormPixel(UINT pixel, UINT expected)
{
    for (UINT shift = 0; shift < 32; shift += 8)
    {
        int delta = int((pixel >> shift) & 255) - int((expected >> shift) & 255);
        if (delta < -1 || delta > 1) return false;
    }
    return true;
}

static void MarkLargeRenderTarget(const char *phase, UINT width = 0, UINT height = 0)
{
    WCHAR path[MAX_PATH], module[MAX_PATH];
    CHAR line[160];
    DWORD module_chars, bytes;
    HANDLE marker;
    int length;

    module_chars = GetModuleFileNameW(NULL, module, ARRAYSIZE(module));
    if (!module_chars || module_chars >= ARRAYSIZE(module))
        return;
    WCHAR *leaf = wcsrchr(module, L'\\');
    if (!leaf || static_cast<SIZE_T>(leaf - module) + 2 >= ARRAYSIZE(path))
        return;
    wcsncpy(path, module, static_cast<SIZE_T>(leaf - module));
    path[leaf - module] = 0;
    const WCHAR marker_name[] = L"\\large-render-targets-progress.txt";
    SIZE_T prefix = static_cast<SIZE_T>(leaf - module);
    if (prefix + ARRAYSIZE(marker_name) > ARRAYSIZE(path))
        return;
    wcscat(path, marker_name);
    marker = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (marker == INVALID_HANDLE_VALUE)
        return;
    length = snprintf(line, sizeof(line), "%s width=%u height=%u\r\n", phase, width, height);
    if (length > 0 && static_cast<SIZE_T>(length) < sizeof(line))
    {
        WriteFile(marker, line, static_cast<DWORD>(length), &bytes, NULL);
        FlushFileBuffers(marker);
    }
    CloseHandle(marker);
}

static UINT TestColorBytes(DXGI_FORMAT format)
{
    if (format == DXGI_FORMAT_R32G32B32A32_FLOAT) return 16;
    if (format == DXGI_FORMAT_R8_UNORM) return 1;
    if (format == DXGI_FORMAT_R8G8_UNORM || format == DXGI_FORMAT_R16_UNORM || format == DXGI_FORMAT_R16_FLOAT)
        return 2;
    return format == DXGI_FORMAT_R16G16B16A16_UNORM ||
           format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R32G32_FLOAT ? 8 : 4;
}

static UINT64 ReadTestColor(const BYTE *row, UINT x, DXGI_FORMAT format, UINT64 *high)
{
    const UINT bytes = TestColorBytes(format);
    UINT64 value = 0;
    memcpy(&value, row + x * bytes, min(bytes, 8u));
    *high = 0;
    if (bytes == 16) memcpy(high, row + x * bytes + 8, 8);
    return value;
}

struct SampleVertexBindings
{
    const char *vertex_source;
    ID3D11Buffer *low;
    ID3D11Buffer *high;
    ID3D11ShaderResourceView *view;
    ID3D11SamplerState *sampler;
    UINT pixel_srv_count = 1;
    UINT pixel_sampler_count = 1;
    ID3D11ShaderResourceView *last_pixel_view = NULL;
    ID3D11SamplerState *last_pixel_sampler = NULL;
    UINT vertex_sampler_count = 1;
    UINT last_pixel_sampler_count = 1;
    UINT vertex_srv_count = 1;
    UINT last_pixel_view_count = 1;
    ID3D11ShaderResourceView *const *pixel_views = NULL;
};

struct SampleVertexData
{
    const char *source;
    const void *data;
    UINT stride;
    UINT elements;
    UINT instance_count;
    UINT step_rate;
};

struct SampleDepthBinding
{
    ID3D11DepthStencilView *view;
    ID3D11DepthStencilState *state;
    UINT stencil_ref;
};

static void TestSample(ID3D11Device *device, ID3D11DeviceContext *context,
        ID3D11ShaderResourceView *view, const char *source, UINT64 expected,
        UINT samples = 1, UINT sample_mask = ~0u, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT width = 1, UINT height = 1,
        DXGI_FORMAT vertex_format = DXGI_FORMAT_UNKNOWN, UINT vertex_mode = 0,
        ID3D11Texture2D **output = NULL, const char *ps_profile = "ps_4_0",
        D3D11_COMPARISON_FUNC comparison = D3D11_COMPARISON_NEVER,
        const DWORD *ps_dxbc = NULL, SIZE_T ps_dxbc_size = 0,
        const DWORD *vs_dxbc = NULL, SIZE_T vs_dxbc_size = 0, const UINT *expected_pixels = NULL,
        const D3D11_SAMPLER_DESC *sampler_desc = NULL, UINT texture_slot = 0, UINT sampler_slot = 0,
        const SampleVertexBindings *bindings = NULL, const SampleVertexData *vertex_data = NULL,
        D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, UINT vertex_count = 3,
        ID3D11SamplerState *second_sampler = NULL, const SampleDepthBinding *depth = NULL,
        ID3D11BlendState *blend = NULL, UINT *readback = NULL, UINT64 expected_high = 0,
        UINT sample_quality = 0)
{
    if (output) *output = NULL;
    HMODULE compiler = (vs_dxbc && ps_dxbc) ? NULL : LoadLibraryW(L"d3dcompiler_47.dll");
    typedef HRESULT (WINAPI *COMPILE)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *,
            ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
    COMPILE compile = compiler ? reinterpret_cast<COMPILE>(GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile && (!vs_dxbc || !ps_dxbc)) { skip("Shader compiler unavailable\n"); return; }
    const char *vs_source = bindings ? bindings->vertex_source : fullscreen_vs;
    if (vertex_format != DXGI_FORMAT_UNKNOWN)
        vs_source = "struct O {float4 p : SV_Position; float4 c : COLOR;};"
                "O main(uint id : SV_VertexID, float4 color : COLOR) { O o;"
                "o.p=float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0,0,1); o.c=color; return o;}";
    if (vertex_mode == 1)
        vs_source = "struct O {float4 p : SV_Position; float4 c : COLOR;};"
                "O main(uint id : SV_VertexID, uint instance : SV_InstanceID, float4 color : COLOR) { O o;"
                "o.p=float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0,0,1);"
                "o.c=instance == 0 ? color : float4(1,0,0,1); return o;}";
    if (vertex_mode == 2)
        vs_source = "struct O {float4 p : SV_Position; float4 extra : TEXCOORD; float4 c : COLOR;};"
                "O main(float2 position : POSITION, float4 color : COLOR) { O o;"
                "o.p=float4(position,0,1); o.extra=o.p; o.c=color; return o;}";
    if (vertex_mode == 3)
        vs_source = "struct O {float4 p : SV_Position; float4 c : COLOR;};"
                "O main(float2 p : POSITION, float a : TEXCOORD0, float b : TEXCOORD1, float c : TEXCOORD2,"
                "float d : TEXCOORD3, float e : TEXCOORD4, float f : TEXCOORD5, float4 color : COLOR) { O o;"
                "o.p=float4(p+float2(a+b+c,d+e+f),0,1); o.c=color; return o;}";
    if (vertex_data) vs_source = vertex_data->source;
    ID3DBlob *vs_code = NULL, *ps_code = NULL, *errors = NULL;
    HRESULT hr;
    if (!vs_dxbc)
    {
        hr = compile(vs_source, strlen(vs_source), NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &vs_code, &errors);
        ok(hr == S_OK, "Compile texture vertex shader: %#lx %s\n", hr, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (errors) { errors->Release(); errors = NULL; }
    }
    if (!ps_dxbc)
    {
        hr = compile(source, strlen(source), NULL, NULL, NULL, "main", ps_profile, 0, 0, &ps_code, &errors);
        ok(hr == S_OK, "Compile texture pixel shader: %#lx %s\n", hr, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (errors) errors->Release();
    }
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Texture2D *target = NULL, *staging = NULL, *resolved = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11SamplerState *sampler = NULL;
    ID3D11Buffer *vertices = NULL, *positions = NULL;
    ID3D11InputLayout *layout = NULL;
    UINT vertex_stride = 0;
    if ((vs_dxbc || vs_code) && (ps_dxbc || ps_code))
    {
        const void *vs_bytes = vs_dxbc ? vs_dxbc : vs_code->GetBufferPointer();
        SIZE_T vs_size = vs_dxbc ? vs_dxbc_size : vs_code->GetBufferSize();
        hr = device->CreateVertexShader(vs_bytes, vs_size, NULL, &vs);
        ok(hr == S_OK, "Create texture vertex shader: %#lx\n", hr);
        hr = device->CreatePixelShader(ps_dxbc ? ps_dxbc : ps_code->GetBufferPointer(),
                ps_dxbc ? ps_dxbc_size : ps_code->GetBufferSize(), NULL, &ps);
        ok(hr == S_OK, "Create texture pixel shader: %#lx\n", hr);
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = 1;
        desc.SampleDesc.Count = samples;
        desc.SampleDesc.Quality = sample_quality;
        desc.Format = format;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (output) desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
        hr = device->CreateTexture2D(&desc, NULL, &target);
        ok(hr == S_OK, "Texture sample output: %#lx\n", hr);
        if (target) hr = device->CreateRenderTargetView(target, NULL, &rtv);
        ok(hr == S_OK && rtv, "Texture sample output view: %#lx\n", hr);
        desc.BindFlags = 0;
        desc.SampleDesc.Count = 1;
        desc.SampleDesc.Quality = 0;
        if (samples > 1)
        {
            hr = device->CreateTexture2D(&desc, NULL, &resolved);
            ok(hr == S_OK && resolved, "Resolve destination: %#lx\n", hr);
        }
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device->CreateTexture2D(&desc, NULL, &staging);
        ok(hr == S_OK, "Texture sample readback: %#lx\n", hr);
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = comparison == D3D11_COMPARISON_NEVER ? D3D11_FILTER_MIN_MAG_MIP_POINT
                : D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = comparison;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr = device->CreateSamplerState(sampler_desc ? sampler_desc : &sd, &sampler);
        ok(hr == S_OK, "Texture sample sampler: %#lx\n", hr);
        if (vertex_mode == 3)
        {
            const FLOAT data[] = {
                -2, 0, .125f, .25f, .625f, .125f, .25f, .625f, 1, 0, 0, 1,
                 2, 0, .125f, .25f, .625f, .125f, .25f, .625f, 0, 1, 0, 1,
                -2,-4, .125f, .25f, .625f, .125f, .25f, .625f, 0, 0, 1, 1
            };
            const D3D11_BUFFER_DESC bd = {sizeof(data), D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
            const D3D11_SUBRESOURCE_DATA initial = {data, 0, 0};
            hr = device->CreateBuffer(&bd, &initial, &vertices);
            ok(hr == S_OK, "Aliased vertex buffer: %#lx\n", hr);
            D3D11_INPUT_ELEMENT_DESC elements[8] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            };
            for (UINT i = 1; i <= 6; ++i)
                elements[i] = {"TEXCOORD", i - 1, DXGI_FORMAT_R32_FLOAT, i, 0, D3D11_INPUT_PER_VERTEX_DATA, 0};
            elements[7] = {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 7, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1};
            hr = device->CreateInputLayout(elements, ARRAYSIZE(elements), vs_bytes, vs_size, &layout);
            ok(hr == S_OK, "Aliased vertex input layout: %#lx\n", hr);
            vertex_stride = sizeof(data) / 3;
        }
        else if (vertex_format != DXGI_FORMAT_UNKNOWN)
        {
            const UINT unorm[] = {0xff00ff00, 0xff00ff00, 0xff00ff00};
            const FLOAT floats[] = {0,1,0,1, 0,1,0,1, 0,1,0,1};
            const USHORT halves[] = {0,0x3c00,0,0x3c00, 0,0x3c00,0,0x3c00, 0,0x3c00,0,0x3c00};
            vertex_stride = vertex_format == DXGI_FORMAT_R8G8B8A8_UNORM ? 4
                    : vertex_format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 16;
            if (vertex_data) vertex_stride = vertex_data->stride;
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = (vertex_data ? vertex_data->elements : 3) * vertex_stride;
            bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA data = {};
            data.pSysMem = vertex_data ? vertex_data->data : vertex_stride == 4 ? static_cast<const void *>(unorm)
                    : vertex_stride == 8 ? static_cast<const void *>(halves) : static_cast<const void *>(floats);
            hr = device->CreateBuffer(&bd, &data, &vertices);
            ok(hr == S_OK, "Color vertex buffer: %#lx\n", hr);
            D3D11_INPUT_ELEMENT_DESC elements[] = {
                {"COLOR", 0, vertex_format, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0}};
            if (vertex_data && vertex_data->instance_count)
            {
                elements[0].InputSlotClass = D3D11_INPUT_PER_INSTANCE_DATA;
                elements[0].InstanceDataStepRate = vertex_data->step_rate;
            }
            hr = device->CreateInputLayout(elements, vertex_mode == 2 ? 2 : 1,
                    vs_bytes, vs_size, &layout);
            ok(hr == S_OK, "Color input layout format %u: %#lx\n", vertex_format, hr);
            if (vertex_mode == 2)
            {
                const FLOAT xy[] = {-1,1, 3,1, -1,-3};
                bd.ByteWidth = sizeof(xy);
                data.pSysMem = xy;
                hr = device->CreateBuffer(&bd, &data, &positions);
                ok(hr == S_OK, "Position vertex buffer: %#lx\n", hr);
            }
        }
        if (vs && ps && rtv && staging && sampler && (samples == 1 || resolved))
        {
            context->ClearState();
            if (vertices && layout)
            {
                context->IASetInputLayout(layout);
                if (vertex_mode == 3)
                {
                    ID3D11Buffer *buffers[8];
                    UINT strides[8], offsets[8];
                    for (UINT i = 0; i < ARRAYSIZE(buffers); ++i)
                    {
                        buffers[i] = vertices;
                        strides[i] = vertex_stride;
                        offsets[i] = i ? (i + 1) * sizeof(FLOAT) : 0;
                    }
                    context->IASetVertexBuffers(0, ARRAYSIZE(buffers), buffers, strides, offsets);
                }
                else
                {
                    UINT offset = 0;
                    context->IASetVertexBuffers(0, 1, &vertices, &vertex_stride, &offset);
                    if (positions)
                    {
                        UINT position_stride = 2 * sizeof(FLOAT);
                        context->IASetVertexBuffers(1, 1, &positions, &position_stride, &offset);
                    }
                }
            }
            const FLOAT black[4] = {0, 0, 0, 0};
            context->ClearRenderTargetView(rtv, black);
            context->OMSetRenderTargets(1, &rtv, depth ? depth->view : NULL);
            if (depth) context->OMSetDepthStencilState(depth->state, depth->stencil_ref);
            context->OMSetBlendState(blend, NULL, sample_mask);
            context->VSSetShader(vs, NULL, 0);
            context->PSSetShader(ps, NULL, 0);
            if (bindings)
            {
                context->VSSetConstantBuffers(0, 1, &bindings->low);
                context->VSSetConstantBuffers(13, 1, &bindings->high);
                context->PSSetConstantBuffers(0, 1, &bindings->low);
                context->PSSetConstantBuffers(13, 1, &bindings->high);
                for (UINT i = 0; i < bindings->vertex_srv_count; ++i)
                    context->VSSetShaderResources(texture_slot + i, 1, &bindings->view);
                for (UINT i = 0; i < bindings->vertex_sampler_count; ++i)
                    context->VSSetSamplers(sampler_slot + i, 1, &bindings->sampler);
            }
            for (UINT i = 0; i < (bindings ? bindings->pixel_srv_count : 1); ++i)
                context->PSSetShaderResources(texture_slot + i, 1,
                        bindings && bindings->pixel_views ? &bindings->pixel_views[i] : &view);
            for (UINT i = 0; i < (bindings ? bindings->pixel_sampler_count : 1); ++i)
                context->PSSetSamplers(sampler_slot + i, 1, &sampler);
            if (bindings && bindings->last_pixel_view)
                for (UINT i = bindings->pixel_srv_count - bindings->last_pixel_view_count;
                     i < bindings->pixel_srv_count; ++i)
                    context->PSSetShaderResources(texture_slot + i, 1, &bindings->last_pixel_view);
            if (bindings && bindings->last_pixel_sampler)
                for (UINT i = bindings->pixel_sampler_count - bindings->last_pixel_sampler_count;
                     i < bindings->pixel_sampler_count; ++i)
                    context->PSSetSamplers(sampler_slot + i, 1, &bindings->last_pixel_sampler);
            if (second_sampler) context->PSSetSamplers(sampler_slot + 1, 1, &second_sampler);
            context->IASetPrimitiveTopology(topology);
            D3D11_VIEWPORT viewport = {0, 0, static_cast<FLOAT>(width), static_cast<FLOAT>(height), 0, 1};
            context->RSSetViewports(1, &viewport);
            if (width * height >= 65536)
                MarkLargeRenderTarget("before-draw", width, height);
            if (vertex_mode == 3) context->DrawInstanced(3, 1, 0, 1);
            else if (vertex_mode == 1) context->DrawInstanced(3, 1, 0, 0);
            else if (vertex_data && vertex_data->instance_count)
                context->DrawInstanced(3, vertex_data->instance_count, 0, 0);
            else context->Draw(vertex_count, 0);
            if (width * height >= 65536)
                MarkLargeRenderTarget("after-draw", width, height);
            if (width * height >= 65536 &&
                GetEnvironmentVariableA("LIBERNT_TEST_LARGE_RT_FENCE_DRAW",
                                        NULL, 0))
            {
                static const D3D11_QUERY_DESC event_desc = {D3D11_QUERY_EVENT, 0};
                ID3D11Query *event = NULL;
                if (SUCCEEDED(device->CreateQuery(&event_desc, &event)))
                {
                    BOOL complete = FALSE;
                    DWORD start = GetTickCount();
                    context->End(event);
                    context->Flush();
                    do
                    {
                        hr = context->GetData(event, &complete, sizeof(complete),
                            D3D11_ASYNC_GETDATA_DONOTFLUSH);
                        if (hr != S_FALSE)
                            break;
                        Sleep(1);
                    } while (GetTickCount() - start < 20000);
                    ok(SUCCEEDED(hr) && complete, "Large draw event: %#lx complete %u\n",
                       hr, complete);
                    MarkLargeRenderTarget("after-draw-fence", width, height);
                    event->Release();
                }
            }
            context->ClearState();
            if (resolved) context->ResolveSubresource(resolved, 0, target, 0, format);
            if (width * height >= 65536)
                MarkLargeRenderTarget("before-copy", width, height);
            context->CopyResource(staging, resolved ? resolved : target);
            if (width * height >= 65536)
                MarkLargeRenderTarget("after-copy", width, height);
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            if (width * height >= 65536)
                MarkLargeRenderTarget("after-map", width, height);
            ok(hr == S_OK, "Map sampled pixel: %#lx\n", hr);
            if (SUCCEEDED(hr))
            {
                if (readback)
                {
                    for (UINT y = 0; y < height; ++y)
                        memcpy(readback + y * width, static_cast<const BYTE *>(map.pData) + y * map.RowPitch,
                               width * sizeof(*readback));
                }
                else if (expected_pixels)
                {
                    for (UINT y = 0; y < height; ++y)
                        for (UINT x = 0; x < width; ++x)
                        {
                            UINT pixel = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch)[x];
                            UINT reference = expected_pixels[y * width + x];
                            ok(MatchesUnormPixel(pixel, reference), "Pixel (%u,%u): %#x expected %#x\n",
                               x, y, pixel, reference);
                        }
                }
                else
                {
                    UINT64 high;
                    UINT64 actual = ReadTestColor(static_cast<const BYTE *>(map.pData), 0, format, &high);
                    bool matches = samples > 1 && TestColorBytes(format) == 4 ?
                                   MatchesUnormPixel(static_cast<UINT>(actual), static_cast<UINT>(expected)) :
                                   actual == expected && high == expected_high;
                    ok(matches, "Sampled texture pixel %#llx:%016llx, expected %#llx:%016llx\n",
                       static_cast<unsigned long long>(high), static_cast<unsigned long long>(actual),
                       static_cast<unsigned long long>(expected_high), static_cast<unsigned long long>(expected));
                }
                if (!readback && !expected_pixels && (width > 1 || height > 1))
                {
                    UINT incorrect = 0, first_x = 0, first_y = 0;
                    UINT64 first_value = 0, first_high = 0;
                    for (UINT y = 0; y < height; ++y)
                        for (UINT x = 0; x < width; ++x)
                        {
                            UINT64 high;
                            UINT64 pixel = ReadTestColor(static_cast<const BYTE *>(map.pData) + y * map.RowPitch, x, format, &high);
                            if (pixel != expected || high != expected_high)
                            {
                                if (!incorrect) { first_x = x; first_y = y; first_value = pixel; first_high = high; }
                                ++incorrect;
                            }
                        }
                    ok(!incorrect, "Raster coverage: %u bad pixels; first (%u,%u)=%#llx:%016llx expected %#llx:%016llx\n",
                       incorrect, first_x, first_y, static_cast<unsigned long long>(first_high),
                       static_cast<unsigned long long>(first_value), static_cast<unsigned long long>(expected_high),
                       static_cast<unsigned long long>(expected));
                }
                context->Unmap(staging, 0);
            }
        }
    }
    if (positions) positions->Release();
    if (vertices) vertices->Release();
    if (layout) layout->Release();
    if (sampler) sampler->Release();
    if (rtv) rtv->Release();
    if (target && output) { *output = target; target = NULL; }
    if (target) target->Release();
    if (resolved) resolved->Release();
    if (staging) staging->Release();
    if (vs) vs->Release();
    if (ps) ps->Release();
    if (vs_code) vs_code->Release();
    if (ps_code) ps_code->Release();
    if (compiler) FreeLibrary(compiler);
}

static void TestCube(ID3D11Device *device, ID3D11DeviceContext *context, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = desc.Height = 4;
    desc.MipLevels = 1;
    desc.ArraySize = 12;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE;
    UINT pixels[12][16];
    D3D11_SUBRESOURCE_DATA initial[12] = {};
    for (UINT face = 0; face < 12; ++face)
    {
        for (UINT i = 0; i < 16; ++i) pixels[face][i] = 0xff000000 | (face + 1);
        initial[face].pSysMem = pixels[face];
        initial[face].SysMemPitch = 16;
    }
    ID3D11Texture2D *cube = NULL, *staging = NULL;
    desc.ArraySize = 7;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &cube);
    ok(hr == S_OK && cube, "Incomplete cube: %#lx %p\n", hr, cube);
    if (cube) { cube->Release(); cube = NULL; }
    desc.ArraySize = 12;
    desc.Height = 2;
    hr = device->CreateTexture2D(&desc, NULL, &cube);
    ok(hr == E_INVALIDARG && !cube, "Nonsquare cube: %#lx %p\n", hr, cube);
    desc.Height = 4;
    hr = device->CreateTexture2D(&desc, initial, &cube);
    ok(hr == S_OK && cube, "Create cube array: %#lx %p\n", hr, cube);
    if (!cube) return;
    ID3D11ShaderResourceView *srv = NULL;
    hr = device->CreateShaderResourceView(cube, NULL, &srv);
    ok(hr == S_OK && srv, "Default cube array view: %#lx\n", hr);
    if (srv)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC actual;
        srv->GetDesc(&actual);
        ok(actual.ViewDimension == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY
                && actual.TextureCubeArray.NumCubes == 2, "Default cube view: %u, cubes %u\n",
                actual.ViewDimension, actual.TextureCubeArray.NumCubes);
        srv->Release(); srv = NULL;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = desc.Format;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
    view.TextureCubeArray.First2DArrayFace = 6;
    view.TextureCubeArray.NumCubes = 1;
    view.TextureCubeArray.MipLevels = ~0u;
    hr = device->CreateShaderResourceView(cube, &view, &srv);
    ok(hr == S_OK && srv, "Second cube view: %#lx\n", hr);
    if (srv) { srv->Release(); srv = NULL; }
    view.TextureCubeArray.NumCubes = 2;
    hr = device->CreateShaderResourceView(cube, &view, &srv);
    ok(hr == E_INVALIDARG && !srv, "Cube view outside array: %#lx\n", hr);
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
    view.TextureCube.MipLevels = 1;
    hr = device->CreateShaderResourceView(cube, &view, &srv);
    ok(hr == S_OK && srv, "Single cube view: %#lx\n", hr);
    if (srv)
    {
        TestSample(device, context, srv, "TextureCube t : register(t0); SamplerState s : register(s0);"
                "float4 main(float4 p : SV_Position) : SV_Target { return t.SampleLevel(s, float3(1,0,0), 0); }", format == DXGI_FORMAT_B8G8R8A8_UNORM ? 0xff010000 : pixels[0][0]);
        srv->Release();
    }
    D3D11_RENDER_TARGET_VIEW_DESC rt = {};
    rt.Format = desc.Format;
    rt.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    rt.Texture2DArray.FirstArraySlice = 8;
    rt.Texture2DArray.ArraySize = 1;
    ID3D11RenderTargetView *rtv = NULL;
    hr = device->CreateRenderTargetView(cube, &rt, &rtv);
    ok(hr == S_OK && rtv, "Cube face render target: %#lx\n", hr);
    if (rtv)
    {
        const FLOAT red[4] = {1, 0, 0, 1};
        context->ClearRenderTargetView(rtv, red);
        for (UINT i = 0; i < 16; ++i) pixels[8][i] = format == DXGI_FORMAT_B8G8R8A8_UNORM ? 0xffff0000 : 0xff0000ff;
        rtv->Release();
    }
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK && staging, "Cube readback array: %#lx\n", hr);
    if (staging)
    {
        // Copy faces individually: a staging array has no cube misc flag.
        for (UINT face = 0; face < 12; ++face)
        {
            context->CopySubresourceRegion(staging, face, 0, 0, 0, cube, face, NULL);
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, face, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map cube face %u: %#lx\n", face, hr);
            if (SUCCEEDED(hr))
            {
                UINT mismatches = 0;
                for (UINT y = 0; y < 4; ++y)
                    for (UINT x = 0; x < 4; ++x)
                        mismatches += reinterpret_cast<UINT *>(static_cast<BYTE *>(map.pData) + y * map.RowPitch)[x] != pixels[face][y * 4 + x];
                ok(!mismatches, "Cube face %u: %u mismatched pixels\n", face, mismatches);
                context->Unmap(staging, face);
            }
        }
        staging->Release();
    }
    cube->Release();
}

static void TestVolume(ID3D11Device *device, ID3D11DeviceContext *context, DXGI_FORMAT format)
{
    D3D11_TEXTURE3D_DESC desc = {};
    desc.Width = desc.Height = desc.Depth = 4;
    desc.MipLevels = 0;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    UINT pixels[3][64] = {};
    D3D11_SUBRESOURCE_DATA initial[3] = {};
    for (UINT mip = 0; mip < 3; ++mip)
    {
        UINT side = 4 >> mip;
        for (UINT i = 0; i < side * side * side; ++i) pixels[mip][i] = 0xff000000 | (mip << 16) | i;
        initial[mip].pSysMem = pixels[mip];
        initial[mip].SysMemPitch = side * 4;
        initial[mip].SysMemSlicePitch = side * side * 4;
    }
    ID3D11Texture3D *volume = NULL, *staging = NULL;
    desc.Depth = 0;
    HRESULT hr = device->CreateTexture3D(&desc, NULL, &volume);
    ok(hr == E_INVALIDARG && !volume, "Zero depth: %#lx\n", hr);
    desc.Depth = 4;
    hr = device->CreateTexture3D(&desc, initial, &volume);
    ok(hr == S_OK && volume, "Create volume: %#lx %p\n", hr, volume);
    if (!volume) return;
    D3D11_TEXTURE3D_DESC actual;
    volume->GetDesc(&actual);
    ok(actual.MipLevels == 3 && actual.Depth == 4, "Volume descriptor: mips %u depth %u\n", actual.MipLevels, actual.Depth);
    ID3D11Resource *resource = NULL;
    hr = volume->QueryInterface(IID_ID3D11Resource, reinterpret_cast<void **>(&resource));
    ok(hr == S_OK && resource, "Volume resource interface: %#lx\n", hr);
    if (resource) resource->Release();
    ID3D11ShaderResourceView *srv = NULL;
    hr = device->CreateShaderResourceView(volume, NULL, &srv);
    ok(hr == S_OK && srv, "Volume shader view: %#lx\n", hr);
    if (srv)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC view;
        srv->GetDesc(&view);
        ok(view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE3D && view.Texture3D.MipLevels == 3,
                "Volume shader view descriptor: %u %u\n", view.ViewDimension, view.Texture3D.MipLevels);
        TestSample(device, context, srv, "Texture3D t : register(t0);"
                "float4 main(float4 p : SV_Position) : SV_Target { return t.Load(int4(0,0,0,1)); }", format == DXGI_FORMAT_B8G8R8A8_UNORM ? 0xff000001 : pixels[1][0]);
        srv->Release();
    }
    D3D11_RENDER_TARGET_VIEW_DESC rt = {};
    rt.Format = desc.Format;
    rt.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
    rt.Texture3D.FirstWSlice = 3;
    rt.Texture3D.WSize = 1;
    ID3D11RenderTargetView *rtv = NULL;
    hr = device->CreateRenderTargetView(volume, &rt, &rtv);
    ok(hr == S_OK && rtv, "Volume slice render target: %#lx\n", hr);
    if (rtv)
    {
        const FLOAT green[4] = {0, 1, 0, 1};
        context->ClearRenderTargetView(rtv, green);
        for (UINT i = 48; i < 64; ++i) pixels[0][i] = 0xff00ff00;
        rtv->Release(); rtv = NULL;
    }
    rt.Texture3D.FirstWSlice = 1;
    rt.Texture3D.WSize = 2;
    hr = device->CreateRenderTargetView(volume, &rt, &rtv);
    ok(hr == S_OK && rtv, "Two volume slices: %#lx\n", hr);
    if (rtv)
    {
        const FLOAT red[4] = {1, 0, 0, 1};
        const UINT pixel = format == DXGI_FORMAT_B8G8R8A8_UNORM ? 0xffff0000 : 0xff0000ff;
        context->ClearRenderTargetView(rtv, red);
        for (UINT i = 16; i < 48; ++i) pixels[0][i] = pixel;
        rtv->Release(); rtv = NULL;
    }
    rt.Texture3D.FirstWSlice = 4;
    hr = device->CreateRenderTargetView(volume, &rt, &rtv);
    ok(hr == E_INVALIDARG && !rtv, "Out of bounds volume slice: %#lx\n", hr);
    D3D11_BOX box = {1, 1, 3, 3, 3, 4};
    const UINT update[4] = {0xff654321, 0xff654321, 0xff654321, 0xff654321};
    context->UpdateSubresource(volume, 0, &box, update, 8, 16);
    for (UINT y = 1; y < 3; ++y)
        for (UINT x = 1; x < 3; ++x) pixels[0][3 * 16 + y * 4 + x] = update[0];
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture3D(&desc, NULL, &staging);
    ok(hr == S_OK && staging, "Volume staging texture: %#lx\n", hr);
    if (staging)
    {
        context->CopyResource(staging, volume);
        for (UINT mip = 0; mip < 3; ++mip)
        {
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, mip, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map volume mip %u: %#lx\n", mip, hr);
            if (SUCCEEDED(hr))
            {
                UINT mismatches = 0, side = 4 >> mip;
                for (UINT z = 0; z < side; ++z)
                    for (UINT y = 0; y < side; ++y)
                        for (UINT x = 0; x < side; ++x)
                            mismatches += reinterpret_cast<UINT *>(static_cast<BYTE *>(map.pData)
                                    + z * map.DepthPitch + y * map.RowPitch)[x] != pixels[mip][z * side * side + y * side + x];
                ok(!mismatches, "Volume mip %u: %u mismatched pixels\n", mip, mismatches);
                context->Unmap(staging, mip);
            }
        }
        staging->Release();
    }
    volume->Release();
}

static void TestVolumeMipView(ID3D11Device *device, ID3D11DeviceContext *context)
{
    D3D11_TEXTURE3D_DESC desc = {};
    desc.Width = 9;
    desc.Height = 7;
    desc.Depth = 5;
    desc.MipLevels = 3;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    UINT zero[9 * 7 * 5] = {};
    UINT mip1[4 * 3 * 2] = {}, mip2[2] = {0xff00ff00, 0};
    mip1[4 * 3] = 0xff0000ff;
    D3D11_SUBRESOURCE_DATA data[] = {{zero, 9 * 4, 9 * 7 * 4}, {mip1, 4 * 4, 4 * 3 * 4}, {mip2, 2 * 4, 2 * 4}};
    ID3D11Texture3D *volume = NULL;
    HRESULT hr = device->CreateTexture3D(&desc, data, &volume);
    ok(hr == S_OK, "Create odd volume with mips: %#lx\n", hr);
    if (FAILED(hr)) return;

    D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = desc.Format;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
    view.Texture3D.MostDetailedMip = 1;
    view.Texture3D.MipLevels = 2;
    ID3D11ShaderResourceView *srv = NULL;
    hr = device->CreateShaderResourceView(volume, &view, &srv);
    ok(hr == S_OK, "Create subrange SRV: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        TestSample(device, context, srv, "Texture3D t : register(t0);"
                "float4 main(float4 p : SV_Position) : SV_Target {"
                " int mip = (int)p.x;"
                " float4 actual = t.Load(int4(0,0,mip == 0 ? 1 : 0,mip));"
                " float4 expected = mip == 0 ? float4(1,0,0,1) : mip == 1 ? float4(0,1,0,1) : 0;"
                " return all(actual == expected) ? float4(0,0,1,1) : float4(1,0,0,1); }",
                0xffff0000, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4);
        srv->Release();
    }
    volume->Release();
}

static void TestGather2D(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const struct
    {
        const char *source;
        UINT expected;
        bool compare;
    } cases[] = {
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.GatherGreen(s, float2(.5,.5)).wzyx;}", 0x090a0605, false},
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.GatherGreen(s, float2(.5,.5), int2(-1,1));}", 0x08090d0c, false},
        {"Texture2D<float4> t; SamplerState s; float4 main(float4 p : SV_Position) : SV_Target {"
         "return t.GatherGreen(s, float2(.5,.5), int2(p.xy) + int2(-1,1));}", 0x08090d0c, false},
        {"Texture2D<float> t; SamplerComparisonState s; float4 main() : SV_Target {"
         "return t.GatherCmp(s, float2(.5,.5), .5);}", 0x0000ffff, true},
        {"Texture2D<float> t; SamplerComparisonState s; float4 main(float4 p : SV_Position) : SV_Target {"
         "return t.GatherCmp(s, float2(.5,.5), .5, int2(p.xy) + int2(-1,1));}", 0x00ffffff, true},
    };
    UINT color[16];
    FLOAT depth[16];
    for (UINT i = 0; i < ARRAYSIZE(color); ++i)
    {
        color[i] = 0xf0200000 | (i << 8) | (i + 128);
        depth[i] = i / 16.0f;
    }
    const UINT mip[4] = {0xaadeef34, 0xaadeef34, 0xaadeef34, 0xaadeef34};
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = desc.Height = 4;
    desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (UINT mode = 0; mode < 2; ++mode)
    {
        const bool compare = mode != 0;
        desc.Format = compare ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.MipLevels = compare ? 1 : 2;
        D3D11_SUBRESOURCE_DATA data[2] = {
            {compare ? static_cast<const void *>(depth) : static_cast<const void *>(color), 16, 0},
            {mip, 8, 0},
        };
        ID3D11Texture2D *texture = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, data, &texture);
        ok(hr == S_OK, "Create Gather4 texture (comparison %u): %#lx\n", mode, hr);
        if (FAILED(hr)) continue;
        ID3D11ShaderResourceView *view = NULL;
        hr = device->CreateShaderResourceView(texture, NULL, &view);
        texture->Release();
        ok(hr == S_OK, "Create Gather4 view (comparison %u): %#lx\n", mode, hr);
        if (FAILED(hr)) continue;
        for (UINT i = 0; i < ARRAYSIZE(cases); ++i)
        {
            if (cases[i].compare != compare) continue;
            trace("Gather4 case %u\n", i);
            TestSample(device, context, view, cases[i].source, cases[i].expected,
                    1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0",
                    compare ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_NEVER);
        }
        view->Release();
    }
}

template <typename Test>
static void RunFeatureLevel11Test(Test test)
{
    HMODULE runtime = LoadLibraryW(L"d3d11.dll");
    auto create = runtime ? reinterpret_cast<decltype(&D3D11CreateDevice)>(
            GetProcAddress(runtime, "D3D11CreateDevice")) : NULL;
    if (!create)
    {
        skip("D3D11 unavailable\n");
        if (runtime) FreeLibrary(runtime);
        return;
    }
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1,
            D3D11_SDK_VERSION, &device, NULL, &context);
    if (SUCCEEDED(hr))
    {
        test(device, context);
        context->Release();
        device->Release();
    }
    else skip("Hardware D3D11 feature level 11_0 unavailable: %#lx\n", hr);
    FreeLibrary(runtime);
}

START_TEST(texture_gather)
{
    RunFeatureLevel11Test(TestGather2D);
}

static void TestIaddNegate(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* IADD with -src0, -src1, both, and -INT_MIN; compare each result before exporting RGBA. */
    static const DWORD ps[] =
    {
        0x43425844, 0xae9383c7, 0xe048d2e0, 0x3425f472, 0xd56f36de, 0x00000001, 0x000001a8, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003, 0x00000000,
        0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853, 0x00000130, 0x00000050, 0x0000004c,
        0x03000065, 0x001020f2, 0x00000000, 0x02000068, 0x00000003, 0x08000036, 0x001000f2, 0x00000000,
        0x00004e46, 0xffffffff, 0x00000000, 0x00000002, 0x80000000, 0x08000036, 0x001000f2, 0x00000001,
        0x00004e46, 0x00000000, 0xffffffff, 0x00000007, 0x00000001, 0x0800001e, 0x00100012, 0x00000002,
        0x80100006, 0x00000041, 0x00000000, 0x00100006, 0x00000001, 0x0800001e, 0x00100022, 0x00000002,
        0x00100556, 0x00000000, 0x80100556, 0x00000041, 0x00000001, 0x0900001e, 0x00100042, 0x00000002,
        0x80100aa6, 0x00000041, 0x00000000, 0x80100aa6, 0x00000041, 0x00000001, 0x0800001e, 0x00100082,
        0x00000002, 0x80100ff6, 0x00000041, 0x00000000, 0x00100ff6, 0x00000001, 0x0a000020, 0x001000f2,
        0x00000002, 0x00100e46, 0x00000002, 0x00004e46, 0x00000001, 0x00000001, 0xfffffff7, 0x80000001,
        0x09000037, 0x001020f2, 0x00000000, 0x00100e46, 0x00000002, 0x00004001, 0x3f800000, 0x00004001,
        0x00000000, 0x0100003e,
    };
    TestSample(device, context, NULL, NULL, 0xffffffff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
            1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, ps, sizeof(ps));
}

START_TEST(iadd_negate)
{
    RunFeatureLevel11Test(TestIaddNegate);
}

static void TestSignedSourceNegate(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* ITOF, IMAD, both halves of IMUL, IMIN and IMAX with signed source modifiers. */
    static const DWORD ps[] =
    {
        0x43425844, 0xbff405ed, 0xca5512ea, 0x5567a99f, 0x6c38825b, 0x00000001, 0x0000022c, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003, 0x00000000,
        0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853, 0x000001b4, 0x00000050, 0x0000006d,
        0x03000065, 0x001020f2, 0x00000000, 0x02000068, 0x00000004, 0x08000036, 0x00100072, 0x00000000,
        0x00004e46, 0x00000003, 0x00000004, 0x00000002, 0x00000000, 0x0600002b, 0x00100012, 0x00000001,
        0x80100006, 0x00000041, 0x00000000, 0x0b000023, 0x00100022, 0x00000001, 0x80100006, 0x00000041,
        0x00000000, 0x00100556, 0x00000000, 0x80100aa6, 0x00000041, 0x00000000, 0x0a000026, 0x00100012,
        0x00000003, 0x00100042, 0x00000001, 0x00100556, 0x00000000, 0x80100006, 0x00000041, 0x00000000,
        0x08000025, 0x00100082, 0x00000001, 0x80100006, 0x00000041, 0x00000000, 0x00004001, 0x00000000,
        0x08000024, 0x00100022, 0x00000003, 0x00004001, 0xfffffffb, 0x80100006, 0x00000041, 0x00000000,
        0x07000018, 0x00100012, 0x00000002, 0x00100006, 0x00000001, 0x00004001, 0xc0400000, 0x0a000020,
        0x001000e2, 0x00000002, 0x00100e46, 0x00000001, 0x00004e46, 0x00000000, 0xfffffff2, 0xfffffff4,
        0xfffffffd, 0x0a000020, 0x00100032, 0x00000003, 0x00100e46, 0x00000003, 0x00004e46, 0xffffffff,
        0xfffffffd, 0x00000000, 0x00000000, 0x07000001, 0x00100042, 0x00000002, 0x00100aa6, 0x00000002,
        0x00100006, 0x00000003, 0x07000001, 0x00100082, 0x00000002, 0x00100ff6, 0x00000002, 0x00100556,
        0x00000003, 0x09000037, 0x001020f2, 0x00000000, 0x00100e46, 0x00000002, 0x00004001, 0x3f800000,
        0x00004001, 0x00000000, 0x0100003e,
    };
    TestSample(device, context, NULL, NULL, 0xffffffff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
            1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, ps, sizeof(ps));
}

START_TEST(signed_source_negate)
{
    RunFeatureLevel11Test(TestSignedSourceNegate);
}

static void TestIndexedShaderIo(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* VS: write o[0+r0.z] at index 1 without changing o0. */
    static const DWORD indexed_vs[] =
    {
        0x43425844, 0x337f0548, 0x08a0328a, 0x016cf663, 0x13620ac7, 0x00000001, 0x00000274, 0x00000003,
        0x0000002c, 0x00000060, 0x000000d0, 0x4e475349, 0x0000002c, 0x00000001, 0x00000008, 0x00000020,
        0x00000000, 0x00000006, 0x00000001, 0x00000000, 0x00000101, 0x565f5653, 0x65747265, 0x00444978,
        0x4e47534f, 0x00000068, 0x00000003, 0x00000008, 0x00000050, 0x00000000, 0x00000000, 0x00000003,
        0x00000000, 0x0000000f, 0x00000050, 0x00000001, 0x00000000, 0x00000003, 0x00000001, 0x0000000f,
        0x00000059, 0x00000000, 0x00000001, 0x00000003, 0x00000002, 0x0000000f, 0x43584554, 0x44524f4f,
        0x5f565300, 0x69736f50, 0x6e6f6974, 0x00000000, 0x58454853, 0x0000019c, 0x00010050, 0x00000067,
        0x04000060, 0x00101012, 0x00000000, 0x00000006, 0x03000065, 0x001020f2, 0x00000000, 0x03000065,
        0x001020f2, 0x00000001, 0x04000067, 0x001020f2, 0x00000002, 0x00000001, 0x0400005b, 0x001020f2,
        0x00000000, 0x00000002, 0x02000068, 0x00000001, 0x07000020, 0x00100012, 0x00000000, 0x00101006,
        0x00000000, 0x00004001, 0x00000001, 0x07000020, 0x00100022, 0x00000000, 0x00101006, 0x00000000,
        0x00004001, 0x00000002, 0x08000036, 0x001020f2, 0x00000002, 0x00004002, 0xbf800000, 0x3f800000,
        0x00000000, 0x3f800000, 0x09000037, 0x00102012, 0x00000002, 0x00100006, 0x00000000, 0x00004001,
        0x40400000, 0x00004001, 0xbf800000, 0x09000037, 0x00102022, 0x00000002, 0x00100556, 0x00000000,
        0x00004001, 0xc0400000, 0x00004001, 0x3f800000, 0x08000036, 0x001020f2, 0x00000000, 0x00004002,
        0x3f800000, 0x00000000, 0x3f800000, 0x00000000, 0x08000036, 0x001020f2, 0x00000001, 0x00004002,
        0x3f800000, 0x3f800000, 0x3f800000, 0x3f800000, 0x07000054, 0x00100042, 0x00000000, 0x00101006,
        0x00000000, 0x00004001, 0x00000000, 0x0700001e, 0x00100042, 0x00000000, 0x00100aa6, 0x00000000,
        0x00004001, 0x00000001, 0x0a000036, 0x00d020f2, 0x00000000, 0x0010002a, 0x00000000, 0x00004002,
        0x3f800000, 0x00000000, 0x00000000, 0x3f800000, 0x0100003e,
    };
    /* PS: read v[1+r0.x].wzyx with offsets -1 and 0 in adjacent lanes.
     * Output green only if both components match the selected TEXCOORD. */
    static const DWORD indexed_ps[] =
    {
        0x43425844, 0x6f9a38b1, 0xbf519931, 0x0a2d715f, 0x53a78bee, 0x00000001, 0x00000248, 0x00000003,
        0x0000002c, 0x0000009c, 0x000000d0, 0x4e475349, 0x00000068, 0x00000003, 0x00000008, 0x00000050,
        0x00000000, 0x00000000, 0x00000003, 0x00000000, 0x00000f0f, 0x00000050, 0x00000001, 0x00000000,
        0x00000003, 0x00000001, 0x00000f0f, 0x00000059, 0x00000000, 0x00000001, 0x00000003, 0x00000002,
        0x00000101, 0x43584554, 0x44524f4f, 0x5f565300, 0x69736f50, 0x6e6f6974, 0x00000000, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003, 0x00000000,
        0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853, 0x00000170, 0x00000050, 0x0000005c,
        0x03000862, 0x001010f2, 0x00000000, 0x03000862, 0x001010f2, 0x00000001, 0x04002064, 0x00101012,
        0x00000002, 0x00000001, 0x0400005b, 0x001010f2, 0x00000000, 0x00000002, 0x03000065, 0x001020f2,
        0x00000000, 0x02000068, 0x00000003, 0x0500001b, 0x00100012, 0x00000000, 0x00101006, 0x00000002,
        0x07000027, 0x00100022, 0x00000000, 0x00100006, 0x00000000, 0x00004001, 0x00000000, 0x0700001e,
        0x00100012, 0x00000000, 0x00100006, 0x00000000, 0x00004001, 0xffffffff, 0x07000036, 0x001000f2,
        0x00000001, 0x00d011b6, 0x00000001, 0x0010000a, 0x00000000, 0x0f000037, 0x001000f2, 0x00000002,
        0x00100556, 0x00000000, 0x00004002, 0x3f800000, 0x00000000, 0x00000000, 0x3f800000, 0x00004002,
        0x00000000, 0x3f800000, 0x00000000, 0x3f800000, 0x07000018, 0x00100032, 0x00000001, 0x00100e46,
        0x00000001, 0x00100e46, 0x00000002, 0x07000001, 0x00100012, 0x00000000, 0x00100006, 0x00000001,
        0x00100556, 0x00000001, 0x0f000037, 0x001020f2, 0x00000000, 0x00100006, 0x00000000, 0x00004002,
        0x00000000, 0x3f800000, 0x00000000, 0x3f800000, 0x00004002, 0x3f800000, 0x00000000, 0x00000000,
        0x3f800000, 0x0100003e,
    };
    TestSample(device, context, NULL, NULL, 0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 2,
               DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
               indexed_ps, sizeof(indexed_ps), indexed_vs, sizeof(indexed_vs));
}

START_TEST(indexed_shader_io)
{
    RunFeatureLevel11Test(TestIndexedShaderIo);
}

static void TestPullModelInterpolation(ID3D11Device *device, ID3D11DeviceContext *context, bool hlsl)
{
    /* Screen-space vertices (0,0), (4,0), (0,4) with clip W = 1, 2, 4. */
    static const DWORD pull_vs[] =
    {
        0x43425844, 0x49a6307d, 0xbdc8255f, 0x1d5073fd, 0xf6541356, 0x00000001, 0x00000290, 0x00000003,
        0x0000002c, 0x00000060, 0x00000100, 0x4e475349, 0x0000002c, 0x00000001, 0x00000008, 0x00000020,
        0x00000000, 0x00000006, 0x00000001, 0x00000000, 0x00000101, 0x565f5653, 0x65747265, 0x00444978,
        0x4e47534f, 0x00000098, 0x00000005, 0x00000008, 0x00000080, 0x00000000, 0x00000000, 0x00000003,
        0x00000000, 0x00000003, 0x00000080, 0x00000001, 0x00000000, 0x00000003, 0x00000001, 0x00000003,
        0x00000080, 0x00000002, 0x00000000, 0x00000003, 0x00000002, 0x00000003, 0x00000080, 0x00000003,
        0x00000000, 0x00000003, 0x00000003, 0x00000003, 0x00000089, 0x00000000, 0x00000001, 0x00000003,
        0x00000004, 0x0000000f, 0x43584554, 0x44524f4f, 0x5f565300, 0x69736f50, 0x6e6f6974, 0x00000000,
        0x58454853, 0x00000188, 0x00010050, 0x00000062, 0x04000060, 0x00101012, 0x00000000, 0x00000006,
        0x03000065, 0x00102032, 0x00000000, 0x03000065, 0x00102032, 0x00000001, 0x03000065, 0x00102032,
        0x00000002, 0x03000065, 0x00102032, 0x00000003, 0x04000067, 0x001020f2, 0x00000004, 0x00000001,
        0x02000068, 0x00000002, 0x07000020, 0x00100012, 0x00000000, 0x00101006, 0x00000000, 0x00004001,
        0x00000001, 0x07000020, 0x00100022, 0x00000000, 0x00101006, 0x00000000, 0x00004001, 0x00000002,
        0x0f000037, 0x001000f2, 0x00000001, 0x00100556, 0x00000000, 0x00004002, 0xc0800000, 0xc1400000,
        0x00000000, 0x40800000, 0x00004002, 0xbf800000, 0x3f800000, 0x00000000, 0x3f800000, 0x0c000037,
        0x001020f2, 0x00000004, 0x00100006, 0x00000000, 0x00004002, 0x40c00000, 0x40000000, 0x00000000,
        0x40000000, 0x00100e46, 0x00000001, 0x07000001, 0x00100032, 0x00000000, 0x00100e46, 0x00000000,
        0x00004001, 0x3f800000, 0x05000036, 0x00102032, 0x00000000, 0x00100e46, 0x00000000, 0x07000000,
        0x00102032, 0x00000001, 0x00100e16, 0x00000000, 0x00004001, 0x3e800000, 0x05000036, 0x00102032,
        0x00000002, 0x00100e46, 0x00000000, 0x08000036, 0x00102032, 0x00000003, 0x00004002, 0x3f400000,
        0x00000000, 0x00000000, 0x00000000, 0x0100003e,
    };
    /* RG: indexed linear input v[column].yx at offsets (7,-4) or (-8,4) / 16.
     * B: perspective X at the same offset inside a divergent branch, with no SV_Position input.
     * A: half the sum of perspective Y at centroid, linear X at sample 0, and flat 0.75. */
    static const DWORD pull_ps[] =
    {
        0x43425844, 0x17b67fed, 0x75d02095, 0xea4fcf31, 0x09327758, 0x00000001, 0x000002c8, 0x00000003,
        0x0000002c, 0x000000a8, 0x000000dc, 0x4e475349, 0x00000074, 0x00000004, 0x00000008, 0x00000068,
        0x00000000, 0x00000000, 0x00000003, 0x00000000, 0x00000303, 0x00000068, 0x00000001, 0x00000000,
        0x00000003, 0x00000001, 0x00000303, 0x00000068, 0x00000002, 0x00000000, 0x00000003, 0x00000002,
        0x00000303, 0x00000068, 0x00000003, 0x00000000, 0x00000003, 0x00000003, 0x00000303, 0x43584554,
        0x44524f4f, 0x00000000, 0x4e47534f, 0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000,
        0x00000000, 0x00000003, 0x00000000, 0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853,
        0x000001e4, 0x00000050, 0x00000079, 0x03002862, 0x00101032, 0x00000000, 0x03002862, 0x00101032,
        0x00000001, 0x03003062, 0x00101032, 0x00000002, 0x03000862, 0x00101032, 0x00000003, 0x0400005b,
        0x00101032, 0x00000000, 0x00000002, 0x03000065, 0x001020f2, 0x00000000, 0x02000068, 0x00000002,
        0x0700001d, 0x00100082, 0x00000000, 0x00101006, 0x00000000, 0x00004001, 0x3e800000, 0x07000001,
        0x00100042, 0x00000000, 0x00100ff6, 0x00000000, 0x00004001, 0x00000001, 0x0f000037, 0x00100032,
        0x00000000, 0x00100ff6, 0x00000000, 0x00004002, 0x00000008, 0x00000014, 0x00000000, 0x00000000,
        0x00004002, 0x00000017, 0xffffffec, 0x00000000, 0x00000000, 0x090000cb, 0x00102032, 0x00000000,
        0x00d01e16, 0x00000000, 0x0010002a, 0x00000000, 0x00100e46, 0x00000000, 0x0304001f, 0x00100ff6,
        0x00000000, 0x070000cb, 0x00102042, 0x00000000, 0x00101006, 0x00000002, 0x00100e46, 0x00000000,
        0x01000012, 0x070000cb, 0x00102042, 0x00000000, 0x00101006, 0x00000002, 0x00100e46, 0x00000000,
        0x01000015, 0x050000cd, 0x00100012, 0x00000001, 0x00101556, 0x00000002, 0x070000cc, 0x00100022,
        0x00000001, 0x00101006, 0x00000000, 0x00004001, 0x00000000, 0x070000cb, 0x00100042, 0x00000001,
        0x00101006, 0x00000003, 0x00100e46, 0x00000000, 0x07000000, 0x00100012, 0x00000001, 0x00100006,
        0x00000001, 0x00100556, 0x00000001, 0x07000000, 0x00100012, 0x00000001, 0x00100006, 0x00000001,
        0x00100aa6, 0x00000001, 0x07000038, 0x00102082, 0x00000000, 0x00100006, 0x00000001, 0x00004001,
        0x3f000000, 0x0100003e,
    };
    static const char source[] =
            "struct Input { centroid noperspective float2 first : TEXCOORD0;"
            " sample noperspective float2 second : TEXCOORD1; sample float2 persp : TEXCOORD2;"
            " nointerpolation float2 fixed_value : TEXCOORD3; };"
            "float4 main(Input i) : SV_Target {"
            " bool right = i.first.x >= 0.25; int2 delta = right ? int2(8,20) : int2(23,-20);"
            " float2 rg;"
            " if (right) rg = EvaluateAttributeSnapped(i.second.yx, delta);"
            " else rg = EvaluateAttributeSnapped(i.first.yx, delta);"
            " float b = EvaluateAttributeSnapped(i.persp.x, delta);"
            " float sample = EvaluateAttributeAtSample(i.first.x, 0);"
            " float a = 0.5 * (EvaluateAttributeAtCentroid(i.persp.y)"
            " + sample + EvaluateAttributeSnapped(i.fixed_value.x, delta));"
            " return float4(rg, b, a); }";
    /* Perspective X,Y = (x/8,y/16) / (1 - x/8 - 3*y/16); linear = (x/4,y/4). */
    static const UINT pixels[] = {0x74243c10, 0x952b7080, 0x822e3c50, 0xa63aaf80};
    TestSample(device, context, NULL, hlsl ? source : NULL, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 2,
               DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
               hlsl ? NULL : pull_ps, hlsl ? 0 : sizeof(pull_ps), pull_vs, sizeof(pull_vs), pixels);
}

START_TEST(pull_model_interpolation)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestPullModelInterpolation(device, context, false);
    });
}

START_TEST(pull_model_interpolation_hlsl)
{
    static const struct { const char *source, *profile; } invalid[] =
    {
        {"float main(float a : TEXCOORD) : SV_Target {return EvaluateAttributeAtCentroid(a);}", "ps_4_1"},
        {"float main(sample float a : TEXCOORD) : SV_Target {return a;}", "ps_4_0"},
        {"float main(float4 p : SV_Position) : SV_Target {return EvaluateAttributeAtSample(p.x, 0);}", "ps_5_0"},
        {"float main(float a : TEXCOORD) : SV_Target {return EvaluateAttributeSnapped(a * 2, int2(0,0));}", "ps_5_0"},
    };
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile)
        skip("Shader compiler unavailable\n");
    else
        for (const auto &test : invalid)
        {
            ID3DBlob *code = NULL;
            HRESULT hr = compile(test.source, strlen(test.source), NULL, NULL, NULL,
                    "main", test.profile, 0, 0, &code, NULL);
            ok(FAILED(hr) && !code, "Invalid shader compiled for %s: %#lx (%s)\n", test.profile, hr, test.source);
            if (code) code->Release();
        }
    if (compiler) FreeLibrary(compiler);

    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestPullModelInterpolation(device, context, true);
    });
}

static void TestSampleOffsets(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const struct
    {
        const char *source;
        UINT expected;
        bool compare;
    } cases[] = {
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.Sample(s, float2(.625,.375), int2(-1,2));}", 0xff00000d, false},
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.SampleLevel(s, float2(.625,.375), 0, int2(-1,2));}", 0xff00000d, false},
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.SampleLevel(s, float2(.625,.375), 1, int2(-1,2));}", 0xff00000d, false},
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.SampleBias(s, float2(.625,.375), .5, int2(-1,2));}", 0xff00000d, false},
        {"Texture2D<float4> t; SamplerState s; float4 main() : SV_Target {"
         "return t.SampleGrad(s, float2(.625,.375), float2(.25,0), float2(0,.25), int2(-1,2));}", 0xff00000d, false},
        {"Texture2D<float> t; SamplerComparisonState s; float4 main() : SV_Target {"
         "return t.SampleCmp(s, float2(.625,.375), .5, int2(-1,2));}", 0xffffffff, true},
        {"Texture2D<float> t; SamplerComparisonState s; float4 main() : SV_Target {"
         "return t.SampleCmpLevelZero(s, float2(.625,.375), .5, int2(-1,2));}", 0xffffffff, true},
    };
    UINT color[16];
    FLOAT depth[16];
    for (UINT i = 0; i < ARRAYSIZE(color); ++i)
    {
        color[i] = 0xff000000 | i;
        depth[i] = (i == 13) ? .75f : .25f;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = desc.Height = 4;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (UINT mode = 0; mode < 2; ++mode)
    {
        const bool compare = mode != 0;
        desc.Format = compare ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
        const D3D11_SUBRESOURCE_DATA data = {
            compare ? static_cast<const void *>(depth) : static_cast<const void *>(color), 16, 0
        };
        ID3D11Texture2D *texture = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, &data, &texture);
        ok(hr == S_OK, "Create sample offset texture (comparison %u): %#lx\n", mode, hr);
        if (FAILED(hr)) continue;
        ID3D11ShaderResourceView *view = NULL;
        hr = device->CreateShaderResourceView(texture, NULL, &view);
        texture->Release();
        ok(hr == S_OK, "Create sample offset view (comparison %u): %#lx\n", mode, hr);
        if (FAILED(hr)) continue;
        for (UINT i = 0; i < ARRAYSIZE(cases); ++i)
        {
            if (cases[i].compare != compare) continue;
            trace("Sample offset case %u\n", i);
            TestSample(device, context, view, cases[i].source, cases[i].expected,
                    1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0",
                    compare ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_NEVER);
        }
        view->Release();
    }
}

START_TEST(texture_sample_offsets)
{
    RunFeatureLevel11Test(TestSampleOffsets);
}

static void TestInputCoverage(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* ps_5_0: green iff vCoverage.x == 1 && SV_Position.x > 0.
     * Use DXBC so the test does not depend on HLSL support for SV_Coverage.
     */
    static const DWORD ps[] = {
        0x43425844, 0x72b22e1b, 0xd6f61fd2, 0x6efe1387, 0x7684fe9e, 0x00000001, 0x00000160, 0x00000003,
        0x0000002c, 0x00000060, 0x00000094, 0x4e475349, 0x0000002c, 0x00000001, 0x00000008, 0x00000020,
        0x00000000, 0x00000001, 0x00000003, 0x00000000, 0x0000010f, 0x505f5653, 0x7469736f, 0x006e6f69,
        0x4e47534f, 0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003,
        0x00000000, 0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853, 0x000000c4, 0x00000050,
        0x00000031, 0x02000862, 0x00023012, 0x04001064, 0x001010f2, 0x00000000, 0x00000001, 0x03000065,
        0x001020f2, 0x00000000, 0x02000068, 0x00000001, 0x06000020, 0x00100012, 0x00000000, 0x0002300a,
        0x00004001, 0x00000001, 0x07000031, 0x00100022, 0x00000000, 0x00004001, 0x00000000, 0x0010100a,
        0x00000000, 0x07000001, 0x00100012, 0x00000000, 0x0010000a, 0x00000000, 0x0010001a, 0x00000000,
        0x0f000037, 0x001020f2, 0x00000000, 0x0010000a, 0x00000000, 0x00004002, 0x00000000, 0x3f800000,
        0x00000000, 0x3f800000, 0x00004002, 0x3f800000, 0x00000000, 0x00000000, 0x3f800000, 0x0100003e,
    };
    TestSample(device, context, NULL, NULL, 0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
            4, 4, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, ps, sizeof(ps));
}

START_TEST(input_coverage)
{
    RunFeatureLevel11Test(TestInputCoverage);
}

static const char coverage_source[] =
        "float4 main(float4 p : SV_Position, uint mask : SV_Coverage) : SV_Target {"
        "return (mask == 1 && p.x > 0) ? float4(0,1,0,1) : float4(1,0,0,1);}";

static void TestInputCoverageHlsl(ID3D11Device *device, ID3D11DeviceContext *context)
{
    TestSample(device, context, NULL, coverage_source, 0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
            4, 4, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0");
}

START_TEST(input_coverage_hlsl)
{
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (compile)
    {
        ID3DBlob *code = NULL;
        HRESULT hr = compile(coverage_source, sizeof(coverage_source) - 1, NULL, NULL, NULL,
                "main", "ps_4_1", 0, 0, &code, NULL);
        ok(FAILED(hr) && !code, "SV_Coverage input unexpectedly compiled for ps_4_1: %#lx\n", hr);
        if (code) code->Release();
    }
    if (compiler) FreeLibrary(compiler);

    RunFeatureLevel11Test(TestInputCoverageHlsl);
}

static void TestRasterizerSampleInfo(ID3D11Device *device, ID3D11DeviceContext *context)
{
    TestSample(device, context, NULL,
            "float4 main() : SV_Target { return GetRenderTargetSampleCount() == 1"
            " ? float4(0,1,0,1) : float4(1,0,0,1); }",
            0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
    TestSample(device, context, NULL,
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float2 pos = GetRenderTargetSamplePosition(p.x < 2 ? 0 : -1);"
            "return all(pos == 0) ? float4(0,1,0,1) : float4(1,0,0,1);}",
            0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
}

START_TEST(rasterizer_sample_info)
{
    RunFeatureLevel11Test(TestRasterizerSampleInfo);
}

static void TestSampleIndex(ID3D11Device *device, ID3D11DeviceContext *context)
{
    TestSample(device, context, NULL,
            "float4 main(uint index : SV_SampleIndex) : SV_Target {"
            "return index == 0 ? float4(0,1,0,1) : float4(1,0,0,1);}",
            0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
    TestSample(device, context, NULL,
            "float4 main(float4 p : SV_Position, uint index : SV_SampleIndex,"
            "bool front : SV_IsFrontFace, uint mask : SV_Coverage) : SV_Target {"
            "return index == 0 && front && mask == 1 && p.x > 0"
            " ? float4(0,1,0,1) : float4(1,0,0,1);}",
            0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0");
}

START_TEST(sample_index)
{
    RunFeatureLevel11Test(TestSampleIndex);
}

static HRESULT WaitForOcclusion(ID3D11DeviceContext *context, ID3D11Query *query, UINT64 *count)
{
    DWORD start = GetTickCount();
    HRESULT hr;
    do
    {
        hr = context->GetData(query, count, sizeof(*count), 0);
        if (hr != S_FALSE) break;
        Sleep(1);
    } while (GetTickCount() - start < 5000);
    return hr;
}

static void TestCoveragePrepass(ID3D11Device *device, ID3D11DeviceContext *context, UINT sample_mask,
        const char *prepass = "uint main(float4 p : SV_Position) : SV_Coverage { return p.x < 2 ? 2 : 1; }",
        UINT covered_columns = 2)
{
    const char *const shaders[] = {
        fullscreen_vs,
        prepass,
        "float4 main() : SV_Target { return float4(0,1,0,1); }",
    };
    static const char *const profiles[] = {"vs_4_0", "ps_5_0", "ps_4_0"};
    static const FLOAT black[4] = {0, 0, 0, 0};
    static const D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    static const D3D11_QUERY_DESC query_desc = {D3D11_QUERY_OCCLUSION, 0};
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps[2] = {};
    ID3D11DepthStencilState *states[3] = {};
    ID3D11Texture2D *depth = NULL, *target = NULL, *staging = NULL;
    ID3D11DepthStencilView *dsv = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11Query *query = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_DEPTH_STENCIL_DESC state = {};
    const UINT expected_samples = (sample_mask & 1) ? 4 * covered_columns : 0;
    HRESULT hr;
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;

    if (!compile)
    {
        skip("Shader compiler unavailable\n");
        goto done;
    }
    for (UINT i = 0; i < ARRAYSIZE(shaders); ++i)
    {
        ID3DBlob *code = NULL, *errors = NULL;
        hr = compile(shaders[i], strlen(shaders[i]), NULL, NULL, NULL, "main", profiles[i], 0, 0, &code, &errors);
        ok(hr == S_OK, "Compile coverage prepass shader %u: %#lx %s\n", i, hr,
           errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (errors) errors->Release();
        if (FAILED(hr)) goto done;
        hr = i ? device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps[i - 1])
               : device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
        code->Release();
        ok(hr == S_OK, "Create coverage prepass shader %u: %#lx\n", i, hr);
        if (FAILED(hr)) goto done;
    }

    desc.Width = desc.Height = 4;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = device->CreateTexture2D(&desc, NULL, &depth);
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(depth, NULL, &dsv);
    ok(hr == S_OK, "Create coverage prepass DSV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    hr = device->CreateTexture2D(&desc, NULL, &target);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(target, NULL, &rtv);
    ok(hr == S_OK, "Create coverage prepass RTV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create coverage prepass staging target: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    state.DepthFunc = D3D11_COMPARISON_LESS;
    state.StencilEnable = TRUE;
    state.StencilReadMask = state.StencilWriteMask = 0xff;
    state.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
                       D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    for (UINT i = 0; i < ARRAYSIZE(states); ++i)
    {
        if (i == 1)
        {
            state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            state.StencilEnable = FALSE;
            state.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        }
        else if (i == 2)
        {
            state.DepthEnable = FALSE;
            state.StencilEnable = TRUE;
            state.FrontFace.StencilFunc = D3D11_COMPARISON_EQUAL;
        }
        state.BackFace = state.FrontFace;
        hr = device->CreateDepthStencilState(&state, &states[i]);
        ok(hr == S_OK, "Create coverage prepass depth/stencil state %u: %#lx\n", i, hr);
        if (FAILED(hr)) goto done;
    }
    hr = device->CreateQuery(&query_desc, &query);
    ok(hr == S_OK, "Create coverage prepass occlusion query: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->ClearState();
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    context->RSSetViewports(1, &viewport);
    context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1, 0);
    context->OMSetRenderTargets(0, NULL, dsv);
    context->OMSetDepthStencilState(states[0], 5);
    context->OMSetBlendState(NULL, NULL, sample_mask);
    context->PSSetShader(ps[0], NULL, 0);
    context->Begin(query);
    context->Draw(3, 0);
    context->End(query);

    context->OMSetBlendState(NULL, NULL, ~0u);
    context->PSSetShader(ps[1], NULL, 0);
    for (UINT i = 1; i < ARRAYSIZE(states); ++i)
    {
        D3D11_MAPPED_SUBRESOURCE map = {};
        context->ClearRenderTargetView(rtv, black);
        context->OMSetRenderTargets(1, &rtv, dsv);
        context->OMSetDepthStencilState(states[i], 0);
        context->Draw(3, 0);
        context->OMSetRenderTargets(0, NULL, NULL);
        context->CopyResource(staging, target);
        hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
        ok(hr == S_OK, "Map coverage prepass result %u: %#lx\n", i, hr);
        if (FAILED(hr)) continue;
        for (UINT y = 0; y < 4; ++y)
        {
            const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
            for (UINT x = 0; x < 4; ++x)
            {
                UINT expected = x < 4 - covered_columns || !expected_samples ? 0xff00ff00 : 0;
                ok(MatchesUnormPixel(row[x], expected), "Coverage prepass %s (%u,%u): %#x expected %#x\n",
                   i == 1 ? "depth" : "stencil", x, y, row[x], expected);
            }
        }
        context->Unmap(staging, 0);
    }
    {
        UINT64 count = ~0ull;
        hr = WaitForOcclusion(context, query, &count);
        ok(hr == S_OK && count == expected_samples, "Coverage prepass occlusion: %#lx, %llu expected %u\n",
           hr, static_cast<unsigned long long>(count), expected_samples);
    }

done:
    context->ClearState();
    if (query) query->Release();
    for (auto ds : states) if (ds) ds->Release();
    if (staging) staging->Release();
    if (rtv) rtv->Release();
    if (target) target->Release();
    if (dsv) dsv->Release();
    if (depth) depth->Release();
    for (auto shader : ps) if (shader) shader->Release();
    if (vs) vs->Release();
    if (compiler) FreeLibrary(compiler);
}

static void TestOutputCoverage(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const UINT pixels[] = {
        0, 0, 0xff00ff00, 0xff00ff00,
        0, 0, 0xff00ff00, 0xff00ff00,
        0, 0, 0xff00ff00, 0xff00ff00,
        0, 0, 0xff00ff00, 0xff00ff00,
    };
    TestSample(device, context, NULL,
            "float4 main(float4 p : SV_Position, out uint coverage : SV_Coverage) : SV_Target {"
            "coverage = p.x < 2 ? 2 : 0x80000001;"
            "return float4(0,1,0,1);}",
            0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, pixels);
    TestSample(device, context, NULL,
            "float4 main(float4 p : SV_Position, uint input : SV_Coverage,"
            "out uint output : SV_Coverage) : SV_Target {"
            "float step = ddx(p.x);"
            "if (p.x < 2) { output = input & ~1u; return float4(1,0,0,1); }"
            "output = input; return float4(0,step,0,1);}",
            0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, pixels);
    TestCoveragePrepass(device, context, ~0u);
}

START_TEST(output_coverage)
{
    RunFeatureLevel11Test(TestOutputCoverage);
}

static void TestEarlyDepthStencil(ID3D11Device *device, ID3D11DeviceContext *context)
{
    TestCoveragePrepass(device, context, ~0u,
            "[earlydepthstencil] void main(float4 p : SV_Position) { clip(p.x - 2); }", 4);
    TestCoveragePrepass(device, context, ~0u,
            "[earlydepthstencil] uint main(float4 p : SV_Position) : SV_Coverage { return p.x < 2 ? 2 : 1; }", 4);
    TestCoveragePrepass(device, context, ~0u,
            "[earlydepthstencil] float main() : SV_Depth { return 1.0; }", 4);
}

START_TEST(early_depth_stencil)
{
    RunFeatureLevel11Test(TestEarlyDepthStencil);
}

static void TestOutputMergerSampleMask(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char shader[] = "float4 main() : SV_Target { return float4(0,1,0,1); }";
    for (UINT mask = 0; mask < 4; ++mask)
        TestSample(device, context, NULL, shader, (mask & 1) ? 0xff00ff00 : 0, 1, mask);
    TestCoveragePrepass(device, context, 2);
}

START_TEST(output_merger_sample_mask)
{
    RunFeatureLevel11Test(TestOutputMergerSampleMask);
}

static ID3DBlob *CompileTestShader(decltype(&D3DCompile) compile, const char *source, const char *profile,
        bool valid = true)
{
    ID3DBlob *code = NULL, *errors = NULL;
    HRESULT hr = compile(source, strlen(source), NULL, NULL, NULL, "main", profile, 0, 0, &code, &errors);
    ok(valid ? hr == S_OK : FAILED(hr), "%s compiling %s: %#lx %s\n", valid ? "Expected success" : "Expected failure",
            source, hr, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
    if (errors) errors->Release();
    return code;
}

static void TestClipCullDistance(ID3D11Device *device, ID3D11DeviceContext *context)
{
#define DISTANCE_POSITION \
    "float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.5, 1.0)"
    static const struct
    {
        const char *vs;
        UINT pixels[4];
        bool points;
    }
    cases[] =
    {
        {"struct O {float4 p:SV_Position; float clip:SV_ClipDistance;};"
         "O main(uint id:SV_VertexID) {O o; o.p=" DISTANCE_POSITION "; o.clip=o.p.x; return o;}",
         {0, 0, 0xff00ff00, 0xff00ff00}, false},
        {"struct O {float4 p:SV_Position; float cull:SV_CullDistance;};"
         "O main(uint id:SV_VertexID) {O o; o.p=" DISTANCE_POSITION "; o.cull=o.p.x; return o;}",
         {0xff00ff00, 0xff00ff00, 0xff00ff00, 0xff00ff00}, false},
        {"struct O {float4 p:SV_Position; float4 clip:SV_ClipDistance; float cull:SV_CullDistance;};"
         "O main(uint id:SV_VertexID) {O o; o.p=" DISTANCE_POSITION "; o.clip=1.0; o.cull=-1.0; return o;}",
         {0, 0, 0, 0}, false},
        {"struct O {float4 p:SV_Position; float clip:SV_ClipDistance;};"
         "O main(uint id:SV_VertexID) {O o; o.p=float4(id == 0 ? -0.75 : (id == 1 ? 0.25 : 0.75),0,0.5,1);"
         "o.clip=o.p.x; return o;}",
         {0, 0, 0xff00ff00, 0xff00ff00}, true},
        {"float4 main(uint id:SV_VertexID):SV_Position {"
         "return float4(id == 0 ? -0.75 : (id == 1 ? 0.25 : 0.75),0,0.5,1);}",
         {0xff00ff00, 0, 0xff00ff00, 0xff00ff00}, true},
        {"struct O {float4 p:SV_Position; float clip:SV_ClipDistance;};"
         "O main(uint id:SV_VertexID) {O o; o.p=float4(0,0,0,10); o.clip=-1; return o;}",
         {0, 0, 0, 0}, true},
        {fullscreen_vs, {0xff00ff00, 0xff00ff00, 0xff00ff00, 0xff00ff00}, false},
    };
#undef DISTANCE_POSITION
    static const char ps[] = "float4 main():SV_Target {return float4(0,1,0,1);}";
    CHAR selection[32];
    DWORD selected_case = 0xffffffffu;
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (GetEnvironmentVariableA("LIBERNT_TEST_CLIP_CULL_CASE", selection, sizeof(selection)))
        selected_case = static_cast<DWORD>(strtoul(selection, NULL, 0));
    if (!compile)
        skip("Shader compiler unavailable\n");
    else for (UINT i = 0; i < ARRAYSIZE(cases); ++i)
    {
        if (selected_case < ARRAYSIZE(cases) && selected_case != i)
            continue;
        ID3DBlob *vs = CompileTestShader(compile, cases[i].vs, "vs_5_0");
        if (!vs) continue;
        if (GetEnvironmentVariableA("LIBERNT_TEST_CLIP_CULL_DUMP", selection, sizeof(selection)))
        {
            HANDLE dump = CreateFileA(selection, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            if (dump != INVALID_HANDLE_VALUE)
            {
                DWORD bytes;
                WriteFile(dump, vs->GetBufferPointer(),
                    static_cast<DWORD>(vs->GetBufferSize()), &bytes, NULL);
                FlushFileBuffers(dump);
                CloseHandle(dump);
            }
            else
            {
                trace("DXBC dump %s failed: %lu\n", selection, GetLastError());
            }
        }
        if (GetEnvironmentVariableA("LIBERNT_TEST_CLIP_CULL_HEX", selection, sizeof(selection)))
        {
            const BYTE *bytes = static_cast<const BYTE *>(vs->GetBufferPointer());
            printf("DXBC_HEX_BEGIN\n");
            for (SIZE_T offset = 0; offset < vs->GetBufferSize(); ++offset)
                printf("%02x", bytes[offset]);
            printf("\nDXBC_HEX_END\n");
        }
        TestSample(device, context, NULL, ps, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, NULL, 0,
                static_cast<const DWORD *>(vs->GetBufferPointer()), vs->GetBufferSize(), cases[i].pixels,
                NULL, 0, 0, NULL, NULL, cases[i].points ? D3D11_PRIMITIVE_TOPOLOGY_POINTLIST
                                                       : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        vs->Release();
    }
    if (compiler) FreeLibrary(compiler);
}

START_TEST(clip_cull_distance)
{
    RunFeatureLevel11Test(TestClipCullDistance);
}

static void TestPrimitiveId(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs[] = "float4 main(uint id : SV_VertexID) : SV_Position {"
            "return float4((id & 1) ? 1.0 : -1.0, (id & 2) ? -1.0 : 1.0, 0.5, 1.0);}";
    static const char ps[] = "float4 main(uint id : SV_PrimitiveID) : SV_Target {"
            "return id == 0 ? float4(0,1,0,1) : (id == 1 ? float4(1,0,0,1) : float4(0,0,1,1));}";
    static const UINT pixels[] = {0xff00ff00, 0xff00ff00, 0xff0000ff, 0xff0000ff};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile)
        skip("Shader compiler unavailable\n");
    else if (ID3DBlob *code = CompileTestShader(compile, vs, "vs_5_0"))
    {
        TestSample(device, context, NULL, ps, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, NULL, 0,
                static_cast<const DWORD *>(code->GetBufferPointer()), code->GetBufferSize(),
                pixels, NULL, 0, 0, NULL, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP, 4);
        code->Release();
    }
    if (compiler) FreeLibrary(compiler);
}

START_TEST(primitive_id)
{
    RunFeatureLevel11Test(TestPrimitiveId);
}

static void TestConservativeDepth(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs_source[] = "float4 main(uint id : SV_VertexID) : SV_Position {"
            "return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.5, 1.0);}";
    static const struct
    {
        const char *probe, *verify;
        FLOAT clear;
        D3D11_COMPARISON_FUNC compare;
        UINT passed_column;
    }
    cases[] =
    {
        {"float4 main(noperspective centroid float4 p : SV_Position, out float d : SV_DepthGreaterEqual) : SV_Target"
         "{ d = p.x < 1 ? 0.625 : 0.875; return float4(0,1,0,1); }",
         "float4 main(float4 p : SV_Position, out float d : SV_Depth) : SV_Target"
         "{ d = p.x < 1 ? 0.625 : 0.75; return float4(1,0,0,1); }",
         0.75f, D3D11_COMPARISON_LESS, 0},
        {"float4 main(noperspective centroid float4 p : SV_Position, out float d : SV_DepthLessEqual) : SV_Target"
         "{ d = p.x < 1 ? 0.125 : 0.375; return float4(0,1,0,1); }",
         "float4 main(float4 p : SV_Position, out float d : SV_Depth) : SV_Target"
         "{ d = p.x < 1 ? 0.25 : 0.375; return float4(1,0,0,1); }",
         0.25f, D3D11_COMPARISON_GREATER, 1},
    };
    static const char *const invalid[] =
    {
        "float2 main() : SV_DepthGreaterEqual { return float2(0,1); }",
        "float main() : SV_DepthLessEqual1 { return 0.0; }",
        "float main(float4 p : SV_Position) : SV_DepthGreaterEqual { return p.z; }",
        "float main(out float a : SV_DepthGreaterEqual) : SV_DepthLessEqual { a = 1.0; return 0.0; }",
    };
    static const D3D11_VIEWPORT viewport = {0, 0, 2, 2, 0, 1};
    static const FLOAT black[] = {0, 0, 0, 0};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11Texture2D *color = NULL, *staging = NULL, *depth = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11DepthStencilView *dsv = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    ID3DBlob *code;
    HRESULT hr;

    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    for (const char *source : invalid)
        if ((code = CompileTestShader(compile, source, "ps_5_0", false))) code->Release();
    if ((code = CompileTestShader(compile, cases[0].probe, "ps_4_1", false))) code->Release();

    if (!(code = CompileTestShader(compile, vs_source, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create conservative depth VS: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    desc.Width = desc.Height = 2;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = device->CreateTexture2D(&desc, NULL, &depth);
    if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(depth, NULL, &dsv);
    ok(hr == S_OK, "Create conservative depth DSV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    hr = device->CreateTexture2D(&desc, NULL, &color);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(color, NULL, &rtv);
    ok(hr == S_OK, "Create conservative depth RTV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create conservative depth staging: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->RSSetViewports(1, &viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    for (const auto &test : cases)
    {
        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, test.clear, 0);
        for (UINT pass = 0; pass < 2; ++pass)
        {
            ID3D11PixelShader *ps = NULL;
            ID3D11DepthStencilState *state = NULL;
            D3D11_DEPTH_STENCIL_DESC ds = {};
            D3D11_MAPPED_SUBRESOURCE map;

            if (!(code = CompileTestShader(compile, pass ? test.verify : test.probe, "ps_5_0"))) break;
            hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps);
            code->Release();
            ok(hr == S_OK, "Create conservative depth PS, compare %u pass %u: %#lx\n", test.compare, pass, hr);
            if (FAILED(hr)) break;
            ds.DepthEnable = TRUE;
            ds.DepthWriteMask = pass ? D3D11_DEPTH_WRITE_MASK_ZERO : D3D11_DEPTH_WRITE_MASK_ALL;
            ds.DepthFunc = pass ? D3D11_COMPARISON_EQUAL : test.compare;
            hr = device->CreateDepthStencilState(&ds, &state);
            ok(hr == S_OK, "Create conservative depth state: %#lx\n", hr);
            if (FAILED(hr)) { ps->Release(); break; }

            context->OMSetRenderTargets(1, &rtv, dsv);
            context->OMSetDepthStencilState(state, 0);
            context->PSSetShader(ps, NULL, 0);
            context->ClearRenderTargetView(rtv, black);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, NULL, NULL);
            context->CopyResource(staging, color);
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map conservative depth color: %#lx\n", hr);
            if (SUCCEEDED(hr))
            {
                for (UINT y = 0; y < 2; ++y)
                {
                    const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
                    for (UINT x = 0; x < 2; ++x)
                    {
                        UINT expected = pass ? 0xff0000ff : x == test.passed_column ? 0xff00ff00 : 0;
                        ok(row[x] == expected, "Compare %u pass %u (%u,%u): %#x, expected %#x\n",
                                test.compare, pass, x, y, row[x], expected);
                    }
                }
                context->Unmap(staging, 0);
            }
            state->Release();
            ps->Release();
        }
    }
    context->ClearState();

done:
    if (vs) vs->Release();
    if (rtv) rtv->Release();
    if (dsv) dsv->Release();
    if (staging) staging->Release();
    if (color) color->Release();
    if (depth) depth->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(conservative_depth)
{
    RunFeatureLevel11Test(TestConservativeDepth);
}

static void TestRasterizerDepthBias(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs_source[] =
        "float4 main(uint id : SV_VertexID) : SV_Position {"
        "return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0.25, 1); }";
    static const char vs_sloped_source[] =
        "float4 main(uint id : SV_VertexID) : SV_Position {"
        "return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, id == 1 ? 0.75 : 0.25, 1); }";
    static const char ps_source[] = "float4 main() : SV_Target { return float4(1,0,0,1); }";
    static const char ps_position_source[] =
        "float4 main(float4 pos : SV_Position) : SV_Target {"
        "return pos.z > 0.375 ? float4(1,0,0,1) : 0; }";
    static const D3D11_VIEWPORT viewport = {0, 0, 2, 2, 0, 1};
    static const FLOAT black[] = {0, 0, 0, 0};
    static const struct { DXGI_FORMAT format; INT bias; } formats[] = {
        {DXGI_FORMAT_D32_FLOAT, 262144}, {DXGI_FORMAT_D24_UNORM_S8_UINT, 262144},
        {DXGI_FORMAT_D16_UNORM, 1024}, {DXGI_FORMAT_UNKNOWN, 0},
    };
    static const struct
    {
        FLOAT clear, slope, clamp;
        INT sign;
        bool sloped, pass_float, pass_unorm;
    } cases[] = {
        {0.255859375f, 0, 0, 1, false, true, true},
        {0.255859375f, 0, 0.00390625f, 1, false, false, false},
        {0.244140625f, 0, 0, -1, false, false, false},
        {0.244140625f, 0, -0.00390625f, -1, false, true, true},
        {0.375f, 0, 0, 0, true, false, false},
        {0.375f, 1, 0, 0, true, true, true},
        {0.375f, 1, 0.03125f, 0, true, false, false},
        // At z=0.25 the D32 offset is half the D24 UNORM offset.
        {0.26171875f, 0, 0, 1, false, false, true},
        {0.255859375f, 0, 0, 0, false, false, false},
    };
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3D11VertexShader *vs = NULL, *vs_sloped = NULL;
    ID3D11PixelShader *ps = NULL, *ps_position = NULL;
    ID3D11Texture2D *color = NULL, *staging = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    D3D11_TEXTURE2D_DESC td = {2, 2, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET};
    D3D11_DEPTH_STENCIL_DESC ds = {};
    ID3D11DepthStencilState *state = NULL;
    ID3DBlob *code;
    HRESULT hr;

    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    if (!(code = CompileTestShader(compile, vs_source, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create depth bias VS: %#lx\n", hr);
    if (FAILED(hr) || !(code = CompileTestShader(compile, vs_sloped_source, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs_sloped);
    code->Release();
    ok(hr == S_OK, "Create sloped depth bias VS: %#lx\n", hr);
    if (FAILED(hr) || !(code = CompileTestShader(compile, ps_source, "ps_5_0"))) goto done;
    hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps);
    code->Release();
    ok(hr == S_OK, "Create depth bias PS: %#lx\n", hr);
    if (FAILED(hr) || !(code = CompileTestShader(compile, ps_position_source, "ps_5_0"))) goto done;
    hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps_position);
    code->Release();
    ok(hr == S_OK, "Create depth bias position PS: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    hr = device->CreateTexture2D(&td, NULL, &color);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(color, NULL, &rtv);
    ok(hr == S_OK, "Create depth bias RTV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&td, NULL, &staging);
    ok(hr == S_OK, "Create depth bias staging: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds.DepthFunc = D3D11_COMPARISON_GREATER;
    hr = device->CreateDepthStencilState(&ds, &state);
    ok(hr == S_OK, "Create depth bias depth state: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->OMSetDepthStencilState(state, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->RSSetViewports(1, &viewport);
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    td.CPUAccessFlags = 0;
    for (const auto &format : formats)
    {
        ID3D11Texture2D *depth = NULL;
        ID3D11DepthStencilView *dsv = NULL;
        if (format.format != DXGI_FORMAT_UNKNOWN)
        {
            td.Format = format.format;
            hr = device->CreateTexture2D(&td, NULL, &depth);
            if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(depth, NULL, &dsv);
            if (depth) depth->Release();
            ok(hr == S_OK, "Create depth bias DSV %u: %#lx\n", format.format, hr);
            if (!dsv) continue;
        }
        context->PSSetShader(dsv ? ps : ps_position, NULL, 0);
        for (UINT i = 0; i < ARRAYSIZE(cases); ++i)
        {
            const auto &test = cases[i];
            if (!dsv && !test.sloped) continue;
            D3D11_RASTERIZER_DESC rs = {};
            rs.FillMode = D3D11_FILL_SOLID;
            rs.CullMode = D3D11_CULL_NONE;
            rs.DepthClipEnable = TRUE;
            rs.DepthBias = format.bias * test.sign;
            rs.SlopeScaledDepthBias = test.slope;
            rs.DepthBiasClamp = test.clamp;
            ID3D11RasterizerState *rasterizer = NULL;
            hr = device->CreateRasterizerState(&rs, &rasterizer);
            ok(hr == S_OK, "Create depth bias rasterizer state %u: %#lx\n", i, hr);
            if (!rasterizer) continue;
            context->RSSetState(rasterizer);
            rasterizer->Release();
            if (dsv) context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, test.clear, 0);
            context->ClearRenderTargetView(rtv, black);
            context->OMSetRenderTargets(1, &rtv, dsv);
            context->VSSetShader(test.sloped ? vs_sloped : vs, NULL, 0);
            context->Draw(3, 0);
            context->OMSetRenderTargets(0, NULL, NULL);
            context->CopyResource(staging, color);
            D3D11_MAPPED_SUBRESOURCE map;
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map depth bias result %u: %#lx\n", i, hr);
            if (SUCCEEDED(hr))
            {
                UINT pixel = *static_cast<const UINT *>(map.pData);
                bool pass = format.format == DXGI_FORMAT_D32_FLOAT ? test.pass_float : test.pass_unorm;
                ok(pixel == (pass ? 0xff0000ffu : 0),
                        "Depth bias format %u case %u: got %#x, expected %s\n",
                        format.format, i, pixel, pass ? "red" : "black");
                context->Unmap(staging, 0);
            }
        }
        if (dsv) dsv->Release();
    }
    context->ClearState();

done:
    if (state) state->Release();
    if (staging) staging->Release();
    if (rtv) rtv->Release();
    if (color) color->Release();
    if (ps_position) ps_position->Release();
    if (ps) ps->Release();
    if (vs_sloped) vs_sloped->Release();
    if (vs) vs->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(rasterizer_depth_bias)
{
    RunFeatureLevel11Test(TestRasterizerDepthBias);
}

START_TEST(primitive_adjacency)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        static const char vs[] =
            "float4 main(uint id : SV_VertexID) : SV_Position {"
            "uint vertex = id >> 1;"
            "return float4(vertex == 1 ? 3 : -1, vertex == 2 ? -3 : 1, 0, 1); }";
        static const char ps[] = "float4 main() : SV_Target { return float4(1,0,0,1); }";
        static const D3D11_PRIMITIVE_TOPOLOGY topologies[] = {
            D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ,
        };
        const SampleVertexBindings bindings = {vs, NULL, NULL, NULL, NULL};
        for (auto topology : topologies)
            TestSample(device, context, NULL, ps, 0xff0000ff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                    1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, NULL, 0, 0, &bindings, NULL, topology, 6);
    });
}

static void TestIndexedCuts(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* Without a cut, any ID above 4 completes the otherwise partial left triangle. */
    static const char vs_source[] = "float4 main(uint id : SV_VertexID) : SV_Position {"
            "float x = (id == 0 || id > 4) ? -1.0 : (id <= 2 ? 0.0 : 1.0);"
            "return float4(x, (id == 4 || id > 4) ? -1.0 : 1.0, 0.0, 1.0); }";
    static const char ps_source[] = "float4 main() : SV_Target { return float4(0,1,0,1); }";
    static const WORD narrow[][6] = {{0, 1, 5, 2, 3, 4}, {0, 1, 0xffff, 2, 3, 4}};
    static const DWORD wide[][6] = {{0, 1, 5, 2, 3, 4}, {0, 1, 0xffffffff, 2, 3, 4}};
    static const UINT widths[] = {16, 32};
    static const UINT arguments[] = {0, 6, 1, 0, 0, 0};
    static const D3D11_PRIMITIVE_TOPOLOGY topologies[] =
    {
        D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP,
    };
    static const D3D11_VIEWPORT viewport = {0, 0, 8, 4, 0, 1};
    static const FLOAT black[] = {0, 0, 0, 0};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Texture2D *color = NULL, *staging = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11RasterizerState *rasterizer = NULL;
    ID3D11Buffer *indirect_args = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_RASTERIZER_DESC rs = {};
    D3D11_BUFFER_DESC args_desc = {};
    D3D11_SUBRESOURCE_DATA args_data = {};
    ID3DBlob *code;
    HRESULT hr;

    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    if (!(code = CompileTestShader(compile, vs_source, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create index cut VS: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    if (!(code = CompileTestShader(compile, ps_source, "ps_5_0"))) goto done;
    hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps);
    code->Release();
    ok(hr == S_OK, "Create index cut PS: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    desc.Width = 8;
    desc.Height = 4;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    hr = device->CreateTexture2D(&desc, NULL, &color);
    if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(color, NULL, &rtv);
    ok(hr == S_OK, "Create index cut RTV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create index cut staging: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    rs.DepthClipEnable = TRUE;
    hr = device->CreateRasterizerState(&rs, &rasterizer);
    ok(hr == S_OK, "Create index cut rasterizer: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    args_desc.ByteWidth = sizeof(arguments);
    args_desc.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
    args_data.pSysMem = arguments;
    hr = device->CreateBuffer(&args_desc, &args_data, &indirect_args);
    ok(hr == S_OK, "Create index cut indirect arguments: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->RSSetViewports(1, &viewport);
    context->RSSetState(rasterizer);
    context->VSSetShader(vs, NULL, 0);
    context->PSSetShader(ps, NULL, 0);
    for (UINT width : widths)
    {
        for (UINT cut = 0; cut <= 1; ++cut)
        {
            D3D11_BUFFER_DESC ib_desc = {};
            D3D11_SUBRESOURCE_DATA initial = {};
            ID3D11Buffer *ib = NULL;
            ib_desc.ByteWidth = width == 16 ? sizeof(narrow[cut]) : sizeof(wide[cut]);
            ib_desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            ib_desc.Usage = D3D11_USAGE_IMMUTABLE;
            initial.pSysMem = width == 16 ? static_cast<const void *>(narrow[cut]) : wide[cut];
            hr = device->CreateBuffer(&ib_desc, &initial, &ib);
            ok(hr == S_OK, "Create %u-bit index buffer for cut %u: %#lx\n", width, cut, hr);
            if (FAILED(hr)) continue;
            context->IASetIndexBuffer(ib, width == 16 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
            for (auto topology : topologies)
            {
                context->IASetPrimitiveTopology(topology);
                for (UINT indirect = 0; indirect <= 1; ++indirect)
                {
                    D3D11_MAPPED_SUBRESOURCE map;
                    context->OMSetRenderTargets(1, &rtv, NULL);
                    context->ClearRenderTargetView(rtv, black);
                    if (indirect) context->DrawIndexedInstancedIndirect(indirect_args, sizeof(UINT));
                    else context->DrawIndexed(6, 0, 0);
                    context->OMSetRenderTargets(0, NULL, NULL);
                    context->CopyResource(staging, color);
                    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
                    ok(hr == S_OK, "Map width %u topology %u cut %u indirect %u: %#lx\n",
                       width, topology, cut, indirect, hr);
                    if (SUCCEEDED(hr))
                    {
                        const UINT *row = static_cast<const UINT *>(map.pData);
                        const UINT left = cut ? 0 : 0xff00ff00;
                        ok(row[0] == left && row[7] == 0xff00ff00,
                           "Width %u topology %u cut %u indirect %u: left %#x right %#x, expected %#x and green\n",
                           width, topology, cut, indirect, row[0], row[7], left);
                        context->Unmap(staging, 0);
                    }
                }
            }
            context->IASetIndexBuffer(NULL, DXGI_FORMAT_UNKNOWN, 0);
            ib->Release();
        }
    }
    context->ClearState();

done:
    if (vs) vs->Release();
    if (ps) ps->Release();
    if (rtv) rtv->Release();
    if (staging) staging->Release();
    if (color) color->Release();
    if (rasterizer) rasterizer->Release();
    if (indirect_args) indirect_args->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(indexed_cuts)
{
    RunFeatureLevel11Test(TestIndexedCuts);
}

static void TestLargeRenderTarget(ID3D11Device *device, ID3D11DeviceContext *context,
        UINT width, UINT height)
{
    static const char shader[] =
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "return p.x > 0 && p.y > 0 ? float4(0,1,0,1) : float4(1,0,0,1); }";
    TestSample(device, context, NULL, shader, 0xff00ff00, 1, ~0u,
            DXGI_FORMAT_R8G8B8A8_UNORM, width, height);
}

static void TestLargeDepthTarget(ID3D11Device *device, ID3D11DeviceContext *context,
        UINT width, UINT height)
{
    static const D3D11_QUERY_DESC query_desc = {D3D11_QUERY_OCCLUSION, 0};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11DepthStencilState *depth_state = NULL;
    ID3D11Query *query = NULL;
    ID3D11Texture2D *depth = NULL;
    ID3D11DepthStencilView *dsv = NULL;
    D3D11_DEPTH_STENCIL_DESC state = {};
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_VIEWPORT viewport = {0, 0, static_cast<FLOAT>(width), static_cast<FLOAT>(height), 0, 1};
    ID3DBlob *code;
    HRESULT hr;

    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    if (!(code = CompileTestShader(compile, fullscreen_vs, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create large depth target VS: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    state.DepthFunc = D3D11_COMPARISON_LESS;
    hr = device->CreateDepthStencilState(&state, &depth_state);
    ok(hr == S_OK, "Create large target depth state: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateQuery(&query_desc, &query);
    ok(hr == S_OK, "Create large target occlusion query: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_D32_FLOAT;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = device->CreateTexture2D(&desc, NULL, &depth);
    ok(hr == S_OK, "Create depth texture: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateDepthStencilView(depth, NULL, &dsv);
    ok(hr == S_OK, "Create depth view: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    context->OMSetDepthStencilState(depth_state, 0);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(0, NULL, dsv);
    for (UINT clear = 0; clear <= 1; ++clear)
    {
        UINT64 count = ~0ull;
        UINT expected = clear ? width * height : 0;
        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, static_cast<FLOAT>(clear), 0);
        context->Begin(query);
        context->Draw(3, 0);
        context->End(query);
        hr = WaitForOcclusion(context, query, &count);
        ok(hr == S_OK && count == expected, "Depth clear %u: %#lx, %llu samples, expected %u\n",
                clear, hr, static_cast<unsigned long long>(count), expected);
        if (FAILED(hr)) break;
    }

done:
    context->ClearState();
    if (dsv) dsv->Release();
    if (depth) depth->Release();
    if (query) query->Release();
    if (depth_state) depth_state->Release();
    if (vs) vs->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(large_render_targets)
{
    static const UINT sizes[] = {8192, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION};
    CHAR selection[64], progress[160];
    DWORD selected_size = 0, selected_axis = 0xffffffffu, selected_kind = 0xffffffffu;
    if (GetEnvironmentVariableA("LIBERNT_TEST_LARGE_RT_SIZE", selection, sizeof(selection)))
        selected_size = static_cast<DWORD>(strtoul(selection, NULL, 0));
    if (GetEnvironmentVariableA("LIBERNT_TEST_LARGE_RT_AXIS", selection, sizeof(selection)))
        selected_axis = static_cast<DWORD>(strtoul(selection, NULL, 0));
    if (GetEnvironmentVariableA("LIBERNT_TEST_LARGE_RT_KIND", selection, sizeof(selection)))
        selected_kind = static_cast<DWORD>(strtoul(selection, NULL, 0));
    auto mark = [&progress](UINT width, UINT height, UINT kind, const char *phase)
    {
        snprintf(progress, ARRAYSIZE(progress), "%s-kind-%u", phase, kind);
        MarkLargeRenderTarget(progress, width, height);
    };
    for (UINT size : sizes)
    {
        if (selected_size && selected_size != size)
            continue;
        for (UINT axis = 0; axis < 2; ++axis)
        {
            UINT width = axis ? 8 : size, height = axis ? size : 8;
            if (selected_axis <= 1 && selected_axis != axis)
                continue;
            if (selected_kind != 1)
            {
                trace("Color target %ux%u\n", width, height);
                mark(width, height, 0, "begin");
                RunFeatureLevel11Test([=](ID3D11Device *device, ID3D11DeviceContext *context)
                {
                    TestLargeRenderTarget(device, context, width, height);
                });
                mark(width, height, 0, "end");
            }
            if (selected_kind != 0)
            {
                trace("Depth target %ux%u\n", width, height);
                mark(width, height, 1, "begin");
                RunFeatureLevel11Test([=](ID3D11Device *device, ID3D11DeviceContext *context)
                {
                    TestLargeDepthTarget(device, context, width, height);
                });
                mark(width, height, 1, "end");
            }
        }
    }
}

static void TestLargeMipBlit(ID3D11Device *device, ID3D11DeviceContext *context, UINT width, UINT height)
{
    const UINT colors[] = {0xff0000ff, 0xff00ff00};
    UINT *pixels = static_cast<UINT *>(HeapAlloc(GetProcessHeap(), 0, width * height * sizeof(UINT)));
    ID3D11Texture2D *texture = NULL, *staging = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_MAPPED_SUBRESOURCE map = {};
    HRESULT hr;

    ok(pixels != NULL, "Allocate mip source pixels\n");
    if (!pixels) return;
    for (UINT y = 0; y < height; ++y)
        for (UINT x = 0; x < width; ++x)
            pixels[y * width + x] = colors[(width > height) ? x >= width / 2 : y >= height / 2];

    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 2;
    desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create mip generation texture: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateShaderResourceView(texture, NULL, &srv);
    ok(hr == S_OK, "Create mip generation view: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    context->UpdateSubresource(texture, 0, NULL, pixels, width * sizeof(UINT), 0);

    desc.Width /= 2;
    desc.Height /= 2;
    desc.MipLevels = 1;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create mip readback texture: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->GenerateMips(srv);
    context->CopySubresourceRegion(staging, 0, 0, 0, 0, texture, 1, NULL);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map generated mip: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        UINT mismatches = 0;
        for (UINT y = 0; y < desc.Height; ++y)
        {
            const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + map.RowPitch * y);
            for (UINT x = 0; x < desc.Width; ++x)
            {
                UINT expected = colors[(width > height) ? x >= desc.Width / 2 : y >= desc.Height / 2];
                if (row[x] != expected)
                {
                    if (!mismatches) trace("First mip mismatch at (%u,%u): %#x instead of %#x\n", x, y, row[x], expected);
                    ++mismatches;
                }
            }
        }
        ok(!mismatches, "%u mip texels differ from the source halves\n", mismatches);
        context->Unmap(staging, 0);
    }

done:
    if (staging) staging->Release();
    if (srv) srv->Release();
    if (texture) texture->Release();
    HeapFree(GetProcessHeap(), 0, pixels);
}

START_TEST(large_mip_blit)
{
    static const UINT sizes[] = {8192, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION};
    for (UINT size : sizes)
        for (UINT axis = 0; axis < 2; ++axis)
        {
            UINT width = axis ? 16 : size, height = axis ? size : 16;
            trace("Generate mip from %ux%u\n", width, height);
            RunFeatureLevel11Test([=](ID3D11Device *device, ID3D11DeviceContext *context)
            {
                TestLargeMipBlit(device, context, width, height);
            });
        }
}

static void TestColorArrayClear(ID3D11Device *device, ID3D11DeviceContext *context)
{
    const FLOAT red[4] = {1, 0, 0, 1}, green[4] = {0, 1, 0, 1};
    D3D11_TEXTURE2D_DESC desc = {8, 8, 2, 4, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_RENDER_TARGET_VIEW_DESC view = {};
    ID3D11Texture2D *texture = NULL, *staging = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create color array: %#lx\n", hr);
    if (FAILED(hr)) return;

    view.Format = desc.Format;
    view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    for (UINT mip = 0; mip < 2; ++mip)
        for (UINT layer = 0; layer < 4; ++layer)
        {
            view.Texture2DArray = {mip, layer, 1};
            hr = device->CreateRenderTargetView(texture, &view, &rtv);
            ok(hr == S_OK, "Create RTV mip %u, layer %u: %#lx\n", mip, layer, hr);
            if (FAILED(hr)) goto done;
            context->ClearRenderTargetView(rtv, red);
            rtv->Release();
        }
    view.Texture2DArray = {1, 1, 2};
    hr = device->CreateRenderTargetView(texture, &view, &rtv);
    ok(hr == S_OK, "Create two-layer RTV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    context->ClearRenderTargetView(rtv, green);
    rtv->Release();

    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create array readback: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    context->CopyResource(staging, texture);
    for (UINT mip = 0; mip < 2; ++mip)
        for (UINT layer = 0; layer < 4; ++layer)
        {
            const UINT sub = D3D11CalcSubresource(mip, layer, 2);
            const UINT expected = mip == 1 && (layer == 1 || layer == 2) ? 0xff00ff00 : 0xff0000ff;
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, sub, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map color mip %u, layer %u: %#lx\n", mip, layer, hr);
            if (FAILED(hr)) goto done;
            UINT bad = 0;
            for (UINT y = 0; y < (8U >> mip); ++y)
            {
                const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
                for (UINT x = 0; x < (8U >> mip); ++x) bad += row[x] != expected;
            }
            ok(!bad, "Color mip %u, layer %u: %u incorrect pixels\n", mip, layer, bad);
            context->Unmap(staging, sub);
        }

done:
    if (staging) staging->Release();
    texture->Release();
}

static void TestDepthArrayClear(ID3D11Device *device, ID3D11DeviceContext *context)
{
    const D3D11_QUERY_DESC query_desc = {D3D11_QUERY_OCCLUSION, 0};
    const D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    D3D11_TEXTURE2D_DESC desc = {8, 8, 2, 4, DXGI_FORMAT_D32_FLOAT, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    D3D11_DEPTH_STENCIL_VIEW_DESC view = {};
    D3D11_DEPTH_STENCIL_DESC depth_desc = {};
    ID3D11Texture2D *texture = NULL;
    ID3D11DepthStencilView *single[4] = {}, *multi = NULL;
    ID3D11DepthStencilState *state = NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11Query *query = NULL;
    ID3DBlob *code;
    HRESULT hr;

    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    if (!(code = CompileTestShader(compile, fullscreen_vs, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create depth array VS: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateQuery(&query_desc, &query);
    ok(hr == S_OK, "Create depth array query: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    depth_desc.DepthEnable = TRUE;
    depth_desc.DepthFunc = D3D11_COMPARISON_LESS;
    hr = device->CreateDepthStencilState(&depth_desc, &state);
    ok(hr == S_OK, "Create depth array LESS state: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create depth array: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    view.Format = desc.Format;
    view.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
    for (UINT layer = 0; layer < 4; ++layer)
    {
        view.Texture2DArray = {1, layer, 1};
        hr = device->CreateDepthStencilView(texture, &view, &single[layer]);
        ok(hr == S_OK, "Create DSV layer %u: %#lx\n", layer, hr);
        if (FAILED(hr)) goto done;
        context->ClearDepthStencilView(single[layer], D3D11_CLEAR_DEPTH, 1, 0);
    }
    view.Texture2DArray = {1, 1, 2};
    hr = device->CreateDepthStencilView(texture, &view, &multi);
    ok(hr == S_OK, "Create two-layer DSV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    context->ClearDepthStencilView(multi, D3D11_CLEAR_DEPTH, 0, 0);

    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    context->RSSetViewports(1, &viewport);
    context->OMSetDepthStencilState(state, 0);
    for (UINT layer = 0; layer < 4; ++layer)
    {
        UINT64 count = ~0ull;
        UINT expected = layer == 1 || layer == 2 ? 0 : 16;
        context->OMSetRenderTargets(0, NULL, single[layer]);
        context->Begin(query);
        context->Draw(3, 0);
        context->End(query);
        hr = WaitForOcclusion(context, query, &count);
        ok(hr == S_OK && count == expected, "Depth layer %u: %#lx, %llu samples, expected %u\n",
                layer, hr, static_cast<unsigned long long>(count), expected);
        if (FAILED(hr)) break;
    }

done:
    context->ClearState();
    if (multi) multi->Release();
    for (auto dsv : single) if (dsv) dsv->Release();
    if (texture) texture->Release();
    if (state) state->Release();
    if (query) query->Release();
    if (vs) vs->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(clear_array_views)
{
    RunFeatureLevel11Test(TestColorArrayClear);
    RunFeatureLevel11Test(TestDepthArrayClear);
}

static void TestVolumeUavClear(ID3D11Device *device, ID3D11DeviceContext *context)
{
    const UINT initial_value = 0x3f800000;
    UINT initial_pixels[16 * 8 * 8], initial_mip[8 * 4 * 4];
    for (UINT &pixel : initial_pixels) pixel = initial_value;
    for (UINT &pixel : initial_mip) pixel = initial_value;
    const D3D11_SUBRESOURCE_DATA initial[] = {
        {initial_pixels, 16 * sizeof(UINT), 16 * 8 * sizeof(UINT)},
        {initial_mip, 8 * sizeof(UINT), 8 * 4 * sizeof(UINT)},
    };

    static const struct
    {
        DXGI_FORMAT format;
        bool float_clear;
        UINT values[4];
        UINT bits;
    } cases[] = {
        {DXGI_FORMAT_R32_FLOAT, true, {}, 0x3f000000},
        {DXGI_FORMAT_R32_UINT, false, {0x2468ace0}, 0x2468ace0},
        {DXGI_FORMAT_R32_FLOAT, false, {0x80000000}, 0x80000000},
        {DXGI_FORMAT_R8G8B8A8_UNORM, false, {0x112, 0x234, 0x356, 0x478}, 0x78563412},
        {DXGI_FORMAT_R8G8B8A8_SINT, false, {0x192, 0x234, 0x3d6, 0x478}, 0x78d63492},
        {DXGI_FORMAT_R11G11B10_FLOAT, false, {0x129a, 0x1b45, 0x1056}, 0x159a2a9a},
    };
    for (const auto &test : cases)
    {
        const DXGI_FORMAT format = test.format;
        D3D11_TEXTURE3D_DESC desc = {16, 8, 8, 2, format,
                D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0};
        D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
        ID3D11Texture3D *texture = NULL, *staging = NULL;
        ID3D11UnorderedAccessView *uav = NULL;
        HRESULT hr = device->CreateTexture3D(&desc, initial, &texture);
        ok(hr == S_OK, "Create volume %u: %#lx\n", format, hr);
        if (FAILED(hr)) continue;

        view.Format = format;
        view.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
        view.Texture3D = {1, 1, 2};
        hr = device->CreateUnorderedAccessView(texture, &view, &uav);
        ok(hr == S_OK, "Create volume view %u: %#lx\n", format, hr);
        if (FAILED(hr)) goto done;
        if (test.float_clear)
        {
            const FLOAT clear[4] = {.5f, 0, 0, 0};
            context->ClearUnorderedAccessViewFloat(uav, clear);
        }
        else context->ClearUnorderedAccessViewUint(uav, test.values);

        desc.BindFlags = 0;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        hr = device->CreateTexture3D(&desc, NULL, &staging);
        ok(hr == S_OK, "Create volume readback %u: %#lx\n", format, hr);
        if (FAILED(hr)) goto done;
        context->CopyResource(staging, texture);
        for (UINT mip = 0; mip < 2; ++mip)
        {
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, mip, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map volume %u mip %u: %#lx\n", format, mip, hr);
            if (FAILED(hr)) break;
            for (UINT z = 0; z < (8U >> mip); ++z)
            {
                const UINT expected = mip == 1 && (z == 1 || z == 2) ? test.bits : initial_value;
                UINT bad = 0;
                for (UINT y = 0; y < (8U >> mip); ++y)
                {
                    const UINT *row = reinterpret_cast<const UINT *>(
                            static_cast<const BYTE *>(map.pData) + z * map.DepthPitch + y * map.RowPitch);
                    for (UINT x = 0; x < (16U >> mip); ++x) bad += row[x] != expected;
                }
                ok(!bad, "Volume %u %s clear mip %u slice %u: %u incorrect pixels\n",
                        format, test.float_clear ? "FLOAT" : "UINT", mip, z, bad);
            }
            context->Unmap(staging, mip);
        }

done:
        if (staging) staging->Release();
        if (uav) uav->Release();
        texture->Release();
    }
}

START_TEST(clear_volume_uav)
{
    RunFeatureLevel11Test(TestVolumeUavClear);
}

#define SMALL_VERTEX_VS(type, check) \
    "struct O {float4 p : SV_Position; float4 c : COLOR;};" \
    "O main(uint id : SV_VertexID, " type "4 v : COLOR) { O o;" \
    "o.p=float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0,0,1);" \
    "o.c=(" check ") ? float4(0,1,0,1) : float4(1,0,0,1); return o;}"

static void TestSmallVertexFormats(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char uint_one[] = SMALL_VERTEX_VS("uint", "v.x == 201 && v.y == 0 && v.z == 0 && v.w == 1");
    static const char uint_two[] = SMALL_VERTEX_VS("uint", "v.x == 201 && v.y == 165 && v.z == 0 && v.w == 1");
    static const char sint_one[] = SMALL_VERTEX_VS("int", "v.x == -55 && v.y == 0 && v.z == 0 && v.w == 1");
    static const char sint_two[] = SMALL_VERTEX_VS("int", "v.x == -55 && v.y == 85 && v.z == 0 && v.w == 1");
    static const char snorm_one[] = SMALL_VERTEX_VS("float", "v.x == -1 && v.y == 0 && v.z == 0 && v.w == 1");
    static const char snorm_two[] = SMALL_VERTEX_VS("float",
            "v.x == -1 && v.y > 0.50 && v.y < 0.51 && v.z == 0 && v.w == 1");
    static const char packed_float[] = SMALL_VERTEX_VS("float",
            "v.x == 0.5 && v.y == 1.5 && v.z == 2.25 && v.w == 1");
    static const struct
    {
        DXGI_FORMAT format;
        UINT stride;
        UINT bits;
        const char *source;
    } cases[] = {
        {DXGI_FORMAT_R8_UINT, 1, 0xc9, uint_one},
        {DXGI_FORMAT_R8_SINT, 1, 0xc9, sint_one},
        {DXGI_FORMAT_R8_SNORM, 1, 0x80, snorm_one},
        {DXGI_FORMAT_R8G8_UINT, 2, 0xa5c9, uint_two},
        {DXGI_FORMAT_R8G8_SINT, 2, 0x55c9, sint_two},
        {DXGI_FORMAT_R8G8_SNORM, 2, 0x4080, snorm_two},
        {DXGI_FORMAT_R16_UINT, 2, 0x00c9, uint_one},
        {DXGI_FORMAT_R16_SINT, 2, 0xffc9, sint_one},
        {DXGI_FORMAT_R16_SNORM, 2, 0x8000, snorm_one},
        {DXGI_FORMAT_R11G11B10_FLOAT, 4, 0x811f0380, packed_float},
    };
    for (const auto &test : cases)
    {
        BYTE payload[3 * sizeof(test.bits)] = {};
        for (UINT vertex = 0; vertex < 3; ++vertex)
            memcpy(payload + vertex * test.stride, &test.bits, test.stride);
        const SampleVertexData data = {test.source, payload, test.stride, 3, 0, 0};
        trace("Vertex format %u\n", test.format);
        TestSample(device, context, NULL,
                "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target {return c;}",
                0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, test.format, 0,
                NULL, "ps_4_0", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, &data);
    }
}
#undef SMALL_VERTEX_VS

START_TEST(small_vertex_formats)
{
    RunFeatureLevel11Test(TestSmallVertexFormats);
}

static void TestInstanceStepRates(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source_tail[] =
            " ? float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0,0,1) : float4(2,2,0,1); "
            "o.c=color; return o;}";
    static const UINT rates[] = {8, 41, 47, 55, 61};
    static const UINT colors[] = {0xff0000ff, 0xff00ff00};

    for (UINT rate : rates)
        for (UINT target = rate - 1; target <= rate; ++target)
        {
            char source[512];
            snprintf(source, sizeof(source),
                    "struct O {float4 p : SV_Position; float4 c : COLOR;};"
                    "O main(uint id : SV_VertexID, uint instance : SV_InstanceID, float4 color : COLOR) "
                    "{ O o; o.p=instance == %u%s", target, source_tail);
            const SampleVertexData data = {source, colors, sizeof(colors[0]), ARRAYSIZE(colors), rate + 1, rate};
            trace("Instance step rate %u, target %u\n", rate, target);
            TestSample(device, context, NULL,
                    "float4 main(float4 p : SV_Position, float4 c : COLOR) : SV_Target {return c;}",
                    colors[target == rate], 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1,
                    DXGI_FORMAT_R8G8B8A8_UNORM, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, &data);
        }
}

START_TEST(instance_step_rates)
{
    RunFeatureLevel11Test(TestInstanceStepRates);
}

static void TestIntegerRenderTarget(ID3D11Device *device, ID3D11DeviceContext *context,
        DXGI_FORMAT format, UINT bytes, bool signed_format, const void *expected)
{
    static const UINT zero[4 * 4 * 4] = {};
    static const char ps_uint[] =
            "uint4 main() : SV_Target { return uint4(0x81234567,0xfffffffe,0x01234567,0x7fc01234); }";
    static const char ps_int[] =
            "int4 main() : SV_Target { return asint(uint4(0x81234567,0xfffffffe,0x01234567,0x7fc01234)); }";
    typedef HRESULT (WINAPI *COMPILE)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *,
            ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    COMPILE compile = compiler ? reinterpret_cast<COMPILE>(GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile) { skip("Shader compiler unavailable\n"); if (compiler) FreeLibrary(compiler); return; }
    const char *source = signed_format ? ps_int : ps_uint;
    ID3DBlob *vs_code = NULL, *ps_code = NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Texture2D *rt = NULL, *readback = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    D3D11_TEXTURE2D_DESC desc = {4, 4, 1, 1, format, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    const D3D11_SUBRESOURCE_DATA init = {zero, 4 * bytes, 0};
    const D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    D3D11_MAPPED_SUBRESOURCE map = {};
    HRESULT hr = compile(fullscreen_vs, strlen(fullscreen_vs), NULL, NULL, NULL,
            "main", "vs_4_0", 0, 0, &vs_code, NULL);
    ok(hr == S_OK, "Compile vertex shader: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = compile(source, strlen(source), NULL, NULL, NULL, "main", "ps_4_0", 0, 0, &ps_code, NULL);
    ok(hr == S_OK, "Compile integer pixel shader %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), NULL, &vs);
    ok(hr == S_OK, "Create vertex shader: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), NULL, &ps);
    ok(hr == S_OK, "Create integer pixel shader: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateTexture2D(&desc, &init, &rt);
    ok(hr == S_OK, "Create integer target %u: %#lx\n", format, hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateRenderTargetView(rt, NULL, &rtv);
    ok(hr == S_OK, "Create integer target view %u: %#lx\n", format, hr);
    if (FAILED(hr)) goto done;
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &readback);
    ok(hr == S_OK, "Create integer readback %u: %#lx\n", format, hr);
    if (FAILED(hr)) goto done;

    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->RSSetViewports(1, &viewport);
    context->VSSetShader(vs, NULL, 0);
    context->PSSetShader(ps, NULL, 0);
    context->OMSetRenderTargets(1, &rtv, NULL);
    context->Draw(3, 0);
    context->ClearState();
    context->CopyResource(readback, rt);
    hr = context->Map(readback, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map integer readback %u: %#lx\n", format, hr);
    if (SUCCEEDED(hr))
    {
        UINT bad = 0;
        for (UINT y = 0; y < 4; ++y)
        {
            const BYTE *row = static_cast<const BYTE *>(map.pData) + y * map.RowPitch;
            for (UINT x = 0; x < 4; ++x)
                bad += memcmp(row + x * bytes, expected, bytes) != 0;
        }
        ok(!bad, "Integer target %u: %u corrupt pixels (first byte %#x, expected %#x)\n",
                format, bad, *static_cast<const BYTE *>(map.pData), *static_cast<const BYTE *>(expected));
        context->Unmap(readback, 0);
    }

done:
    if (readback) readback->Release();
    if (rtv) rtv->Release();
    if (rt) rt->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_code) ps_code->Release();
    if (vs_code) vs_code->Release();
    FreeLibrary(compiler);
}

START_TEST(integer_render_targets)
{
    static const UINT wide[] = {0x81234567, 0xfffffffe, 0x01234567, 0x7fc01234};
    static const BYTE u8[] = {255, 255, 255, 255}, s8[] = {0x80, 0xfe, 0x7f, 0x7f};
    static const UINT16 u16[] = {65535, 65535, 65535, 65535},
                        s16[] = {0x8000, 0xfffe, 0x7fff, 0x7fff};
    static const UINT u10a2 = 0xffffffff;
    static const struct { DXGI_FORMAT format; UINT bytes; bool signed_format; const void *expected; } cases[] = {
        {DXGI_FORMAT_R32_UINT, 4, false, wide},
        {DXGI_FORMAT_R32_SINT, 4, true, wide},
        {DXGI_FORMAT_R32G32_UINT, 8, false, wide},
        {DXGI_FORMAT_R32G32_SINT, 8, true, wide},
        {DXGI_FORMAT_R32G32B32A32_UINT, 16, false, wide},
        {DXGI_FORMAT_R32G32B32A32_SINT, 16, true, wide},
        {DXGI_FORMAT_R8_UINT, 1, false, u8},
        {DXGI_FORMAT_R8G8_SINT, 2, true, s8},
        {DXGI_FORMAT_R8G8B8A8_UINT, 4, false, u8},
        {DXGI_FORMAT_R16_SINT, 2, true, s16},
        {DXGI_FORMAT_R16G16_UINT, 4, false, u16},
        {DXGI_FORMAT_R16G16B16A16_SINT, 8, true, s16},
        {DXGI_FORMAT_R10G10B10A2_UINT, 4, false, &u10a2},
    };
    for (const auto &test : cases)
        RunFeatureLevel11Test([&](ID3D11Device *device, ID3D11DeviceContext *context)
            { TestIntegerRenderTarget(device, context, test.format, test.bytes, test.signed_format, test.expected); });
}

static void TestIntegerRtvClear(ID3D11Device *device, ID3D11DeviceContext *context,
        DXGI_FORMAT format, const FLOAT values[4], UINT expected)
{
    UINT initial[16];
    D3D11_TEXTURE2D_DESC desc = {4, 4, 2, 4, format, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_SUBRESOURCE_DATA data[8];
    D3D11_RENDER_TARGET_VIEW_DESC view = {};
    ID3D11Texture2D *texture = NULL, *staging = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    for (UINT &pixel : initial) pixel = 1;
    for (UINT sub = 0; sub < ARRAYSIZE(data); ++sub)
        data[sub] = {initial, (sub & 1) ? 8u : 16u, 0};
    HRESULT hr = device->CreateTexture2D(&desc, data, &texture);
    ok(hr == S_OK, "Create integer RTV array %u: %#lx\n", format, hr);
    if (FAILED(hr)) return;

    view.Format = format;
    view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    view.Texture2DArray = {1, 1, 2};
    hr = device->CreateRenderTargetView(texture, &view, &rtv);
    ok(hr == S_OK, "Create two-layer integer RTV %u: %#lx\n", format, hr);
    if (FAILED(hr)) goto done;
    context->ClearRenderTargetView(rtv, values);

    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create integer RTV readback %u: %#lx\n", format, hr);
    if (FAILED(hr)) goto done;
    context->CopyResource(staging, texture);
    for (UINT layer = 0; layer < 4; ++layer)
        for (UINT mip = 0; mip < 2; ++mip)
        {
            const UINT sub = D3D11CalcSubresource(mip, layer, 2);
            const UINT pixel = mip == 1 && (layer == 1 || layer == 2) ? expected : 1u;
            D3D11_MAPPED_SUBRESOURCE map = {};
            hr = context->Map(staging, sub, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map integer RTV format %u, mip %u, layer %u: %#lx\n", format, mip, layer, hr);
            if (FAILED(hr)) goto done;
            UINT bad = 0;
            for (UINT y = 0; y < (4U >> mip); ++y)
            {
                const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
                for (UINT x = 0; x < (4U >> mip); ++x) bad += row[x] != pixel;
            }
            ok(!bad, "Integer RTV format %u, mip %u, layer %u: %u mismatches (first %#x, expected %#x)\n",
                    format, mip, layer, bad, *static_cast<const UINT *>(map.pData), pixel);
            context->Unmap(staging, sub);
        }
done:
    if (staging) staging->Release();
    if (rtv) rtv->Release();
    texture->Release();
}

static void TestIntegerRtvClearR32Uint()
{
    static const FLOAT values[4] = {4294967296.0f, 0, 0, 0};
    RunFeatureLevel11Test([&](ID3D11Device *device, ID3D11DeviceContext *context)
        { TestIntegerRtvClear(device, context, DXGI_FORMAT_R32_UINT, values, 0xffffffff); });
}

START_TEST(clear_integer_rtv_r32_uint)
{
    TestIntegerRtvClearR32Uint();
}

START_TEST(clear_integer_rtv)
{
    static const struct { DXGI_FORMAT format; FLOAT values[4]; UINT expected; } cases[] = {
        {DXGI_FORMAT_R8G8B8A8_SINT, {-129, -2.5f, 3.5f, 200}, 0x7f04fe80},
        {DXGI_FORMAT_R16G16_UINT, {-9, 70000, 0, 0}, 0xffff0000},
        {DXGI_FORMAT_R10G10B10A2_UINT, {10000, 4.5f, 5.5f, 9}, 0xc06013ff},
        {DXGI_FORMAT_R32_SINT, {-4294967296.0f, 0, 0, 0}, 0x80000000},
    };
    TestIntegerRtvClearR32Uint();
    for (const auto &test : cases)
        RunFeatureLevel11Test([&](ID3D11Device *device, ID3D11DeviceContext *context)
            { TestIntegerRtvClear(device, context, test.format, test.values, test.expected); });
}

static void TestTwoSidedStencil(ID3D11Device *device, ID3D11DeviceContext *context, DXGI_FORMAT format)
{
    static const D3D11_QUERY_DESC query_desc = {D3D11_QUERY_OCCLUSION, 0};
    static const D3D11_VIEWPORT viewport = {0, 0, 4, 4, 0, 1};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11Texture2D *depth = NULL, *copy = NULL;
    ID3D11DepthStencilView *dsv = NULL, *copy_dsv = NULL;
    ID3D11RasterizerState *raster[2] = {};
    ID3D11DepthStencilState *verify = NULL;
    ID3D11Query *query = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_RASTERIZER_DESC raster_desc = {};
    D3D11_DEPTH_STENCIL_DESC stencil = {};
    ID3DBlob *code;
    UINT support = 0;
    HRESULT hr;

    if (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    {
        hr = device->CheckFormatSupport(format, &support);
        ok(hr == S_OK && (support & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL),
                "D32S8 depth-stencil format support: %#lx, caps %#x\n", hr, support);
        if (FAILED(hr) || !(support & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL)) goto done;
    }
    if (!compile) { skip("Shader compiler unavailable\n"); goto done; }
    if (!(code = CompileTestShader(compile, fullscreen_vs, "vs_5_0"))) goto done;
    hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
    code->Release();
    ok(hr == S_OK, "Create stencil VS: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    desc.Width = desc.Height = 4;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = format;
    desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    hr = device->CreateTexture2D(&desc, NULL, &depth);
    ok(hr == S_OK, "Create stencil texture: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateDepthStencilView(depth, NULL, &dsv);
    ok(hr == S_OK, "Create stencil view: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    if (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    {
        hr = device->CreateTexture2D(&desc, NULL, &copy);
        if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(copy, NULL, &copy_dsv);
        ok(hr == S_OK, "Create D32S8 copy target: %#lx\n", hr);
        if (FAILED(hr)) goto done;
    }

    raster_desc.FillMode = D3D11_FILL_SOLID;
    raster_desc.CullMode = D3D11_CULL_NONE;
    raster_desc.DepthClipEnable = TRUE;
    for (UINT back = 0; back < 2; ++back)
    {
        raster_desc.FrontCounterClockwise = back != 0;
        hr = device->CreateRasterizerState(&raster_desc, &raster[back]);
        ok(hr == S_OK, "Create stencil rasterizer %u: %#lx\n", back, hr);
        if (FAILED(hr)) goto done;
    }

    stencil.DepthFunc = D3D11_COMPARISON_ALWAYS;
    stencil.StencilEnable = TRUE;
    stencil.StencilReadMask = stencil.StencilWriteMask = 0xff;
    stencil.FrontFace = stencil.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
            D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_EQUAL};
    hr = device->CreateDepthStencilState(&stencil, &verify);
    ok(hr == S_OK, "Create stencil verify state: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateQuery(&query_desc, &query);
    ok(hr == S_OK, "Create stencil occlusion query: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    context->RSSetViewports(1, &viewport);
    context->OMSetRenderTargets(0, NULL, dsv);
    stencil.DepthEnable = TRUE;
    stencil.DepthFunc = D3D11_COMPARISON_LESS;
    stencil.FrontFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_REPLACE,
            D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    for (UINT path = 0; path < 3; ++path)
    {
        ID3D11DepthStencilState *write = NULL;
        stencil.BackFace = {D3D11_STENCIL_OP_INCR_SAT, D3D11_STENCIL_OP_INVERT,
                D3D11_STENCIL_OP_ZERO, path == 0 ? D3D11_COMPARISON_NEVER : D3D11_COMPARISON_ALWAYS};
        hr = device->CreateDepthStencilState(&stencil, &write);
        ok(hr == S_OK, "Create two-sided stencil state %u: %#lx\n", path, hr);
        if (FAILED(hr)) goto done;
        for (UINT back = 0; back < 2; ++back)
        {
            UINT64 count = ~0ull;
            UINT expected = path == 1 || (back && path == 0) ? 0 : 16;
            UINT written = back ? (path == 0 ? 3 : path == 1 ? 253 : 0) : 5;
            context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, path == 1 ? 0 : 1, 2);
            if (copy)
            {
                context->OMSetRenderTargets(0, NULL, NULL);
                context->CopyResource(copy, depth);
                context->OMSetRenderTargets(0, NULL, copy_dsv);
            }
            context->RSSetState(raster[back]);
            context->OMSetDepthStencilState(write, 5);
            context->Begin(query);
            context->Draw(3, 0);
            context->End(query);
            hr = WaitForOcclusion(context, query, &count);
            ok(hr == S_OK && count == expected, "Stencil path %u, back %u: %#lx, %llu samples, expected %u\n",
                    path, back, hr, static_cast<unsigned long long>(count), expected);
            if (FAILED(hr)) break;

            count = ~0ull;
            context->OMSetDepthStencilState(verify, written);
            context->Begin(query);
            context->Draw(3, 0);
            context->End(query);
            hr = WaitForOcclusion(context, query, &count);
            ok(hr == S_OK && count == 16, "Stencil path %u, back %u, value %u: %#lx, %llu matches\n",
                    path, back, written, hr, static_cast<unsigned long long>(count));
            if (FAILED(hr)) break;
        }
        write->Release();
        if (FAILED(hr)) goto done;
    }

done:
    context->ClearState();
    if (query) query->Release();
    if (verify) verify->Release();
    for (auto state : raster) if (state) state->Release();
    if (copy_dsv) copy_dsv->Release();
    if (copy) copy->Release();
    if (dsv) dsv->Release();
    if (depth) depth->Release();
    if (vs) vs->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(two_sided_stencil)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
            { TestTwoSidedStencil(device, context, DXGI_FORMAT_D24_UNORM_S8_UINT); });
}

START_TEST(d32s8_depth_stencil)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
            { TestTwoSidedStencil(device, context, DXGI_FORMAT_D32_FLOAT_S8X24_UINT); });
}

static void TestD32S8PlaneSrvs(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char depth_ps[] =
        "Texture2D<float> depth : register(t0); SamplerState s : register(s0);"
        "uint main() : SV_Target {"
        "float z = depth.Load(int3(9,8,0));"
        "return depth.SampleLevel(s, float2(0.5,0.5), 0) == z ? asuint(z) : 0; }";
    static const char stencil_ps[] =
        "Texture2D<uint4> stencil : register(t0);"
        "uint main() : SV_Target { return stencil.Load(int3(9,8,0)).y; }";
    D3D11_TEXTURE2D_DESC td = {34, 18, 2, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE};
    ID3D11Texture2D *texture = NULL, *copy = NULL;
    HRESULT hr = device->CreateTexture2D(&td, NULL, &texture);
    ok(hr == S_OK, "Create typeless D32S8: %#lx\n", hr);
    if (!texture) return;
    hr = device->CreateTexture2D(&td, NULL, &copy);
    ok(hr == S_OK, "Create typeless D32S8 copy: %#lx\n", hr);

    for (UINT mip = 0; copy && mip < td.MipLevels; ++mip)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        ID3D11DepthStencilView *dsv = NULL;
        ID3D11ShaderResourceView *depth = NULL, *stencil = NULL;
        dd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dd.Texture2D.MipSlice = mip;
        sd.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = mip;
        sd.Texture2D.MipLevels = 1;
        hr = device->CreateDepthStencilView(texture, &dd, &dsv);
        ok(hr == S_OK, "Create D32S8 DSV for mip %u: %#lx\n", mip, hr);
        hr = device->CreateShaderResourceView(copy, &sd, &depth);
        ok(hr == S_OK, "Create D32S8 depth SRV for mip %u: %#lx\n", mip, hr);
        sd.Format = DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
        hr = device->CreateShaderResourceView(copy, &sd, &stencil);
        ok(hr == S_OK, "Create D32S8 stencil SRV for mip %u: %#lx\n", mip, hr);
        if (dsv && depth && stencil)
        {
            const UINT stencil_value = mip ? 0x4d : 0xa6;
            context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL,
                    mip ? 0.75f : 0.25f, static_cast<UINT8>(stencil_value));
            context->CopySubresourceRegion(copy, mip, 0, 0, 0, texture, mip, NULL);
            TestSample(device, context, depth, depth_ps, mip ? 0x3f400000 : 0x3e800000, 1, ~0u, DXGI_FORMAT_R32_UINT);
            TestSample(device, context, stencil, stencil_ps, stencil_value, 1, ~0u, DXGI_FORMAT_R32_UINT);
        }
        if (stencil) stencil->Release();
        if (depth) depth->Release();
        if (dsv) dsv->Release();
    }
    if (copy) copy->Release();
    texture->Release();
}

START_TEST(d32s8_plane_srvs)
{
    RunFeatureLevel11Test(TestD32S8PlaneSrvs);
}

static void CheckShaderLod(ID3D11Device *device, ID3D11DeviceContext *context,
        ID3D11ShaderResourceView *view, const char *source, UINT reference,
        const D3D11_SAMPLER_DESC &sampler, UINT slot = 0)
{
    UINT pixels[16];
    for (UINT &pixel : pixels) pixel = reference;
    TestSample(device, context, view, source, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 4, 4,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1", D3D11_COMPARISON_NEVER,
            NULL, 0, NULL, 0, pixels, &sampler, slot, slot);
}

static void TestShaderLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
            "Texture2D t; SamplerState s;"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float2 a = p.xy * 0.5, b = p.xy * 0.0625;"
            "return 0.5 + 0.125 * float4(t.CalculateLevelOfDetail(s, a),"
            "t.CalculateLevelOfDetailUnclamped(s, a), t.CalculateLevelOfDetailUnclamped(s, b),"
            "t.CalculateLevelOfDetail(s, b)); }";
    static const char constant_coords[] =
            "Texture2D t : register(t2); SamplerState s : register(s2);"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float2 q = float2(0.5, 0.5);"
            "return float4(t.CalculateLevelOfDetail(s, q),"
            "t.CalculateLevelOfDetailUnclamped(s, q) < -16.0,"
            "0.25 * t.CalculateLevelOfDetail(s, p.xy * 0.5),"
            "t.CalculateLevelOfDetailUnclamped(s, p.xy * 0.125) == 0.0); }";
    static const struct
    {
        UINT first, count;
        FLOAT bias, min_lod, max_lod;
        UINT reference;
    } cases[] =
    {
        {0, 1, 0, 0, D3D11_FLOAT32_MAX, 0x8060bf80},
        {1, 1, 0, 0, D3D11_FLOAT32_MAX, 0x80409f80},
        {0, 3, 0, 0, D3D11_FLOAT32_MAX, 0x8060bfbf},
        {0, 2, 0, 0, D3D11_FLOAT32_MAX, 0x8060bf9f},
        {1, 2, 0, 0, D3D11_FLOAT32_MAX, 0x80409f9f},
        {0, 3, 0.5f, 0.75f, 1.25f, 0x9770cfa7},
    };
    ID3D11Texture2D *texture = NULL;
    D3D11_TEXTURE2D_DESC td = {};
    D3D11_SAMPLER_DESC sd = {};

    td.Width = td.Height = 8;
    td.MipLevels = 3;
    td.ArraySize = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    HRESULT hr = device->CreateTexture2D(&td, NULL, &texture);
    ok(hr == S_OK, "Create LOD source texture: %#lx\n", hr);
    if (FAILED(hr)) return;

    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    for (const auto &c : cases)
    {
        ID3D11ShaderResourceView *srv = NULL;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = td.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MostDetailedMip = c.first;
        vd.Texture2D.MipLevels = c.count;
        hr = device->CreateShaderResourceView(texture, &vd, &srv);
        ok(hr == S_OK, "Create LOD view at mip %u with %u levels: %#lx\n", c.first, c.count, hr);
        if (FAILED(hr)) continue;
        sd.MipLODBias = c.bias;
        sd.MinLOD = c.min_lod;
        sd.MaxLOD = c.max_lod;
        CheckShaderLod(device, context, srv, source, c.reference, sd);
        srv->Release();
    }
    sd.MipLODBias = sd.MinLOD = 0;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    CheckShaderLod(device, context, NULL, source, 0x80808080, sd);
    CheckShaderLod(device, context, NULL, constant_coords, 0xff000000, sd, 2);

    ID3D11ShaderResourceView *srv = NULL;
    hr = device->CreateShaderResourceView(texture, NULL, &srv);
    ok(hr == S_OK, "Create full LOD view: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        CheckShaderLod(device, context, srv, constant_coords, 0xff80ff00, sd, 2);
        sd.MinLOD = 0.75f;
        sd.MaxLOD = 1.25f;
        sd.MipLODBias = 0.5f;
        CheckShaderLod(device, context, srv, constant_coords, 0x0050ffbf, sd, 2);
        srv->Release();
    }
    texture->Release();
}

static void TestShaderLodDimensions(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const struct
    {
        const char *type, *coord;
        D3D11_SRV_DIMENSION dim;
        UINT slices;
    } cases[] =
    {
        {"Texture1D",        "p.x * 0.25",                            D3D11_SRV_DIMENSION_TEXTURE1D, 1},
        {"Texture1DArray",   "p.x * 0.25",                            D3D11_SRV_DIMENSION_TEXTURE1DARRAY, 2},
        {"Texture2DArray",   "p.xy * 0.25",                           D3D11_SRV_DIMENSION_TEXTURE2DARRAY, 2},
        {"Texture3D",        "float3(0, 0, p.y * 0.25)",              D3D11_SRV_DIMENSION_TEXTURE3D, 1},
        {"TextureCube",      "float3(p.xy * 0.5 - 1.0, 1.0)",        D3D11_SRV_DIMENSION_TEXTURECUBE, 6},
        {"TextureCubeArray", "float3(p.xy * 0.5 - 1.0, 1.0)",        D3D11_SRV_DIMENSION_TEXTURECUBEARRAY, 12},
    };
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    const UINT bind = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    for (const auto &c : cases)
    {
        ID3D11Resource *texture;
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = format;
        view.ViewDimension = c.dim;
        HRESULT hr;
        if (c.dim == D3D11_SRV_DIMENSION_TEXTURE1D || c.dim == D3D11_SRV_DIMENSION_TEXTURE1DARRAY)
        {
            ID3D11Texture1D *tex = NULL;
            D3D11_TEXTURE1D_DESC d = {8, 2, c.slices, format, D3D11_USAGE_DEFAULT, bind, 0, 0};
            hr = device->CreateTexture1D(&d, NULL, &tex);
            texture = tex;
            view.Texture1DArray.MipLevels = 2;
            view.Texture1DArray.ArraySize = c.slices;
        }
        else if (c.dim == D3D11_SRV_DIMENSION_TEXTURE3D)
        {
            ID3D11Texture3D *tex = NULL;
            D3D11_TEXTURE3D_DESC d = {8, 8, 8, 2, format, D3D11_USAGE_DEFAULT, bind, 0, 0};
            hr = device->CreateTexture3D(&d, NULL, &tex);
            texture = tex;
            view.Texture3D.MipLevels = 2;
        }
        else
        {
            ID3D11Texture2D *tex = NULL;
            const UINT misc = c.slices >= 6 ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
            D3D11_TEXTURE2D_DESC d = {8, 8, 2, c.slices, format, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, misc};
            hr = device->CreateTexture2D(&d, NULL, &tex);
            texture = tex;
            if (c.dim == D3D11_SRV_DIMENSION_TEXTURE2DARRAY)
            {
                view.Texture2DArray.MipLevels = 2;
                view.Texture2DArray.ArraySize = c.slices;
            }
            else if (c.dim == D3D11_SRV_DIMENSION_TEXTURECUBE)
                view.TextureCube.MipLevels = 2;
            else
            {
                view.TextureCubeArray.MipLevels = 2;
                view.TextureCubeArray.NumCubes = c.slices / 6;
            }
        }
        ok(hr == S_OK, "Create LOD %s texture: %#lx\n", c.type, hr);
        if (FAILED(hr)) continue;
        ID3D11ShaderResourceView *srv = NULL;
        hr = device->CreateShaderResourceView(texture, &view, &srv);
        ok(hr == S_OK, "Create LOD %s view: %#lx\n", c.type, hr);
        if (SUCCEEDED(hr))
        {
            char source[512];
            sprintf(source, "%s t; SamplerState s; float4 main(float4 p : SV_Position) : SV_Target {"
                    "return float4(0.25 * t.CalculateLevelOfDetail(s, %s),"
                    "0.25 * t.CalculateLevelOfDetailUnclamped(s, %s), 0, 1); }", c.type, c.coord, c.coord);
            CheckShaderLod(device, context, srv, source, 0xff004040, sampler);
            srv->Release();
        }
        texture->Release();
    }
}

START_TEST(shader_lod)
{
    RunFeatureLevel11Test(TestShaderLod);
    RunFeatureLevel11Test(TestShaderLodDimensions);
}

static void TestResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    const char *source =
            "Texture2D<float4> t; SamplerState s;"
            "float4 main() : SV_Target {"
            " float4 v=t.SampleLevel(s,float2(.5,.5),0);"
            " return float4(v.g+.25*v.r,t.Load(int3(0,0,0)).r,t.Load(int3(0,0,1)).g,1);}";
    const char *gather =
            "Texture2D<float4> t; SamplerState s;"
            "float4 main() : SV_Target { float2 uv=float2(.5,.5);"
            " return float4(0, .25*t.GatherRed(s,uv).x + t.GatherGreen(s,uv).x, 0, 1);}";
    const char *lod =
            "Texture2D t; SamplerState s;"
            "float4 main() : SV_Target { float2 uv=float2(.5,.5);"
            " return float4(.25*t.CalculateLevelOfDetail(s,uv), 0,"
            " t.CalculateLevelOfDetailUnclamped(s,uv) < -16, 1);}";
    const UINT red = 0xff0000ff, green = 0xff00ff00, blue = 0xffff0000;
    const UINT mip0[16] = {red, red, red, red, red, red, red, red,
            red, red, red, red, red, red, red, red};
    const UINT mip1[4] = {green, green, green, green};
    const D3D11_SUBRESOURCE_DATA data[] = {{mip0, 16, 0}, {mip1, 8, 0}, {&blue, 4, 0}};
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = td.Height = 4;
    td.MipLevels = ARRAYSIZE(data);
    td.ArraySize = td.SampleDesc.Count = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.MiscFlags = D3D11_RESOURCE_MISC_RESOURCE_CLAMP;
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&td, data, &texture);
    ok(hr == S_OK, "Create resource-clamped texture: %#lx\n", hr);
    if (FAILED(hr)) return;

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    const struct
    {
        UINT first, count;
        FLOAT clamp;
        UINT expected, expected_gather, expected_lod;
    } cases[] =
    {
        {0, 3, 0.0f, 0xffffff40, 0xff004000, 0xffff0000},
        {0, 3, 1.5f, 0xffff0080, 0xff000000, 0xffff0060},
        {1, 2, 1.5f, 0xff000080, 0xff00ff00, 0xffff0020},
        {0, 3, 2.25f, 0xff000000, 0xff000000, 0xffff0000},
        {0, 1, 0.5f, 0xff000000, 0xff000000, 0xffff0000},
        {0, 3, 0.0f, 0xffffff40, 0xff004000, 0xffff0000},
    };
    for (const auto &c : cases)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = td.Format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MostDetailedMip = c.first;
        vd.Texture2D.MipLevels = c.count;
        ID3D11ShaderResourceView *view = NULL;
        hr = device->CreateShaderResourceView(texture, &vd, &view);
        ok(hr == S_OK, "Create resource-clamp view (%u, %u): %#lx\n", c.first, c.count, hr);
        if (FAILED(hr)) continue;
        context->SetResourceMinLOD(texture, c.clamp);
        FLOAT actual = context->GetResourceMinLOD(texture);
        ok(actual == c.clamp, "Resource MinLOD %.3f, expected %.3f\n", actual, c.clamp);
        TestSample(device, context, view, source, c.expected, 1, ~0u, td.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, &c.expected, &sd);
        TestSample(device, context, view, gather, c.expected_gather, 1, ~0u, td.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, &c.expected_gather, &sd);
        TestSample(device, context, view, lod, c.expected_lod, 1, ~0u, td.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, &c.expected_lod, &sd);
        view->Release();
    }
    texture->Release();
}

static void CheckSingleMipResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context,
        ID3D11Resource *texture, ID3D11ShaderResourceView *view, const char *source,
        const char *profile, FLOAT first_mip, UINT visible)
{
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    const FLOAT clamps[] = {first_mip, first_mip + .25f, 0.0f};
    for (FLOAT clamp : clamps)
    {
        const UINT expected = clamp > first_mip ? 0xff000000 : visible;
        context->SetResourceMinLOD(texture, clamp);
        TestSample(device, context, view, source, expected, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, profile, D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, &expected, &sd);
    }
}

static void TestArrayViewResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
        "Texture2DArray<float4> t; SamplerState s;"
        "float4 main() : SV_Target {"
        "float4 a = t.SampleLevel(s, float3(.5,.5,0), 0);"
        "float4 b = t.Load(int4(0,0,1,0));"
        "return float4(a.r,b.g,a.a,1);}";
    const UINT blue = 0xffff0000, red = 0xff0000ff, green = 0xff00ff00;
    const UINT base[4] = {blue, blue, blue, blue};
    const D3D11_SUBRESOURCE_DATA data[] = {
        {base, 8, 0}, {&blue, 4, 0}, {base, 8, 0},
        {&red, 4, 0}, {base, 8, 0}, {&green, 4, 0},
    };
    const D3D11_TEXTURE2D_DESC desc = {2, 2, 2, 3, DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
        D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, data, &texture);
    ok(hr == S_OK, "Create resource-clamped array: %#lx\n", hr);
    if (FAILED(hr)) return;

    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    vd.Format = desc.Format;
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
    vd.Texture2DArray.MostDetailedMip = 1;
    vd.Texture2DArray.MipLevels = 1;
    vd.Texture2DArray.FirstArraySlice = 1;
    vd.Texture2DArray.ArraySize = 2;
    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateShaderResourceView(texture, &vd, &view);
    ok(hr == S_OK, "Create resource-clamped array subview: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        CheckSingleMipResourceMinLod(device, context, texture, view, source, "ps_4_0", 1.0f, 0xffffffff);
        view->Release();
    }
    texture->Release();
}

static void TestCubeArrayResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
        "TextureCubeArray<float4> t; SamplerState s;"
        "float4 main() : SV_Target { return float4("
        "t.SampleLevel(s,float4(1,0,0,1),0).rgb,1); }";
    const UINT blue = 0xffff0000, red = 0xff0000ff;
    D3D11_SUBRESOURCE_DATA data[12] = {};
    for (UINT face = 0; face < ARRAYSIZE(data); ++face)
        data[face] = {face < 6 ? &blue : &red, sizeof(UINT), 0};
    const D3D11_TEXTURE2D_DESC desc = {1, 1, 1, ARRAYSIZE(data), DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0,
        D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, data, &texture);
    ok(hr == S_OK, "Create resource-clamped cube array: %#lx\n", hr);
    if (FAILED(hr)) return;

    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateShaderResourceView(texture, NULL, &view);
    ok(hr == S_OK, "Create resource-clamped cube array view: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        CheckSingleMipResourceMinLod(device, context, texture, view, source, "ps_4_1", 0.0f, red);
        view->Release();
    }
    texture->Release();
}

static void TestVolumeViewResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
        "Texture3D<float4> t; SamplerState s;"
        "float4 main() : SV_Target {"
        "float4 a = t.SampleLevel(s, float3(.5,.5,.5), 0);"
        "float4 b = t.Load(int4(0,0,0,0));"
        "return float4(a.r,b.b,b.a,1);}";
    static const char dynamic_load[] =
        "Texture3D<float4> t; SamplerState s;"
        "float4 main(float4 p : SV_Position) : SV_Target {"
        "float4 a = t.SampleLevel(s, float3(.5,.5,.5), 0);"
        "float4 b = t.Load(int4(0,0,0,int(p.x)));"
        "return float4(a.r,b.b,b.a,1);}";
    const UINT mip0[8] = {};
    const UINT mip1 = 0xffff00ff;
    const D3D11_SUBRESOURCE_DATA data[] = {{mip0, 8, 16}, {&mip1, 4, 4}};
    const D3D11_TEXTURE3D_DESC desc = {2, 2, 2, 2, DXGI_FORMAT_R8G8B8A8_UNORM,
        D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
    ID3D11Texture3D *texture = NULL;
    HRESULT hr = device->CreateTexture3D(&desc, data, &texture);
    ok(hr == S_OK, "Create resource-clamped volume: %#lx\n", hr);
    if (FAILED(hr)) return;

    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    vd.Format = desc.Format;
    vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
    vd.Texture3D.MostDetailedMip = 1;
    vd.Texture3D.MipLevels = 1;
    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateShaderResourceView(texture, &vd, &view);
    ok(hr == S_OK, "Create resource-clamped volume subview: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        trace("Volume MinLOD with literal mip\n");
        CheckSingleMipResourceMinLod(device, context, texture, view, source, "ps_4_0", 1.0f, 0xffffffff);
        trace("Volume MinLOD with dynamic mip (requires P43D v4 on PS4)\n");
        CheckSingleMipResourceMinLod(device, context, texture, view, dynamic_load, "ps_4_0", 1.0f, 0xffffffff);
        view->Release();
    }
    texture->Release();
}

static void TestComparisonResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context,
        DXGI_FORMAT depth_format, bool array)
{
    static const char source[] =
        "Texture2D<float> t; SamplerComparisonState s;"
        "float4 main(float4 p : SV_Position) : SV_Target {"
        "float4 a = t.GatherCmp(s, float2(.5,.5), .5);"
        "float4 b = t.GatherCmp(s, float2(.5,.5), .5, int2(p.xy) + int2(1,0));"
        "return float4(a.xy, b.zw);}";
    static const char array_source[] =
        "Texture2DArray<float> t; SamplerComparisonState s;"
        "float4 main(float4 p : SV_Position) : SV_Target {"
        "float4 a = t.GatherCmp(s, float3(.5,.5,1), .5);"
        "float4 b = t.GatherCmp(s, float3(.5,.5,1), .5, int2(p.xy) + int2(1,0));"
        "return float4(a.xy, b.zw);}";
    static const char sample_source[] =
        "Texture2D<float> t; SamplerComparisonState s;"
        "float4 main() : SV_Target {"
        "float2 q = float2(.25,.25);"
        "return float4(t.SampleCmp(s,q,.5), t.SampleCmp(s,q,.5,int2(1,0)),"
        "t.SampleCmpLevelZero(s,q,.5), t.SampleCmpLevelZero(s,q,.5,int2(1,0)));}";
    static const char sample_array_source[] =
        "Texture2DArray<float> t; SamplerComparisonState s;"
        "float4 main() : SV_Target {"
        "float3 q = float3(.25,.25,1);"
        "return float4(t.SampleCmp(s,q,.5), t.SampleCmp(s,q,.5,int2(1,0)),"
        "t.SampleCmpLevelZero(s,q,.5), t.SampleCmpLevelZero(s,q,.5,int2(1,0)));}";
    const FLOAT texels[] = {.75f, .75f, .75f, .75f};
    const FLOAT other[] = {.25f, .25f, .25f, .25f};
    const D3D11_SUBRESOURCE_DATA data[] = {
        {array ? other : texels, 2 * sizeof(FLOAT), 0},
        {other, 2 * sizeof(FLOAT), 0},
        {texels, 2 * sizeof(FLOAT), 0},
    };
    const bool depth = depth_format != DXGI_FORMAT_UNKNOWN;
    const bool depth16 = depth_format == DXGI_FORMAT_D16_UNORM;
    const D3D11_TEXTURE2D_DESC desc = {2, 2, 1, array ? 3u : 1u,
        depth16 ? DXGI_FORMAT_R16_TYPELESS : depth ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_R32_FLOAT,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | (depth ? D3D11_BIND_DEPTH_STENCIL : 0u), 0,
        D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, depth ? NULL : data, &texture);
    ok(hr == S_OK, "Create resource-clamped comparison texture (depth format %u, array %u): %#lx\n",
            depth_format, array, hr);
    if (FAILED(hr)) return;

    if (depth)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
        dd.Format = depth_format;
        dd.ViewDimension = array ? D3D11_DSV_DIMENSION_TEXTURE2DARRAY : D3D11_DSV_DIMENSION_TEXTURE2D;
        for (UINT slice = 0; slice < desc.ArraySize; ++slice)
        {
            if (array)
            {
                dd.Texture2DArray.FirstArraySlice = slice;
                dd.Texture2DArray.ArraySize = 1;
            }
            ID3D11DepthStencilView *dsv = NULL;
            hr = device->CreateDepthStencilView(texture, &dd, &dsv);
            ok(hr == S_OK, "Create comparison texture depth view (slice %u): %#lx\n", slice, hr);
            if (FAILED(hr))
            {
                texture->Release();
                return;
            }
            context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, slice == desc.ArraySize - 1 ? .75f : .25f, 0);
            dsv->Release();
        }
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
    vd.Format = depth16 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R32_FLOAT;
    if (array)
    {
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
        vd.Texture2DArray.MipLevels = 1;
        vd.Texture2DArray.FirstArraySlice = 1;
        vd.Texture2DArray.ArraySize = 2;
    }
    else
    {
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
    }
    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateShaderResourceView(texture, &vd, &view);
    ok(hr == S_OK, "Create resource-clamped comparison view: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const FLOAT clamps[] = {0.0f, .25f, 0.0f};
        const D3D11_COMPARISON_FUNC funcs[] = {D3D11_COMPARISON_LESS, D3D11_COMPARISON_GREATER};
        for (FLOAT clamp : clamps)
        {
            context->SetResourceMinLOD(texture, clamp);
            for (D3D11_COMPARISON_FUNC func : funcs)
            {
                const UINT expected = (clamp > 0.0f) == (func == D3D11_COMPARISON_GREATER) ? ~0u : 0u;
                trace("GatherCmp MinLOD %.2f, comparison %u, depth format %u, array %u\n",
                      clamp, func, depth_format, array);
                TestSample(device, context, view, array ? array_source : source, expected, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                        1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", func);
                trace("SampleCmp MinLOD %.2f, comparison %u, depth format %u, array %u\n",
                      clamp, func, depth_format, array);
                TestSample(device, context, view, array ? sample_array_source : sample_source,
                        expected, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                        1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", func);
            }
        }
        if (!depth && !array)
        {
            trace("GatherCmp with an unbound SRV\n");
            TestSample(device, context, NULL, source, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                    1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_GREATER);
            trace("SampleCmp with an unbound SRV\n");
            TestSample(device, context, NULL, sample_source, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                    1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_GREATER);
        }
        view->Release();
    }
    texture->Release();
}

static void TestBcSampling(ID3D11Device *device, ID3D11DeviceContext *context, bool resource_clamp);

static void TestIntegerResourceMinLod(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
        "Texture2D<uint4> t;"
        "float4 main() : SV_Target {"
        "uint4 v = t.Load(int3(0,0,0));"
        "return float4(v.x == 19, v.x == 0, v.w == 1, v.w == 0);}";
    const struct
    {
        DXGI_FORMAT format;
        UINT texel, normal_pixel, empty_pixel;
    } cases[] = {
        {DXGI_FORMAT_R32_UINT, 19, 0x00ff00ff, 0x00ffff00},
        {DXGI_FORMAT_R8G8B8A8_UINT, 0x07000013, 0x000000ff, 0xff00ff00},
    };
    for (const auto &c : cases)
    {
        const D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, c.format, {1, 0}, D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_RESOURCE_CLAMP};
        const D3D11_SUBRESOURCE_DATA data = {&c.texel, sizeof(c.texel), 0};
        ID3D11Texture2D *texture = NULL;
        ID3D11ShaderResourceView *view = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, &data, &texture);
        ok(hr == S_OK, "Create clamped integer texture %#x: %#lx\n", c.format, hr);
        if (FAILED(hr)) continue;
        hr = device->CreateShaderResourceView(texture, NULL, &view);
        ok(hr == S_OK, "Create integer SRV %#x: %#lx\n", c.format, hr);
        if (SUCCEEDED(hr))
        {
            const FLOAT clamps[] = {0.0f, 0.25f, 0.0f};
            for (FLOAT clamp : clamps)
            {
                context->SetResourceMinLOD(texture, clamp);
                trace("Integer SRV format %#x MinLOD %.2f\n", c.format, clamp);
                TestSample(device, context, view, source, clamp > 0.0f ? c.empty_pixel : c.normal_pixel,
                        1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0");
            }
            view->Release();
        }
        texture->Release();
    }
}

START_TEST(resource_min_lod)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
        char path[MAX_PATH];
        if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)))
            trace("PS4 UMD: %s\n", path);
        TestResourceMinLod(device, context);
        TestArrayViewResourceMinLod(device, context);
        TestCubeArrayResourceMinLod(device, context);
        TestVolumeViewResourceMinLod(device, context);
        const DXGI_FORMAT depth_formats[] = {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D16_UNORM};
        for (DXGI_FORMAT depth_format : depth_formats)
        {
            TestComparisonResourceMinLod(device, context, depth_format, false);
            TestComparisonResourceMinLod(device, context, depth_format, true);
        }
        TestBcSampling(device, context, true);
        TestIntegerResourceMinLod(device, context);
    });
}

static void TestNativeMip2dSampling(ID3D11Device *device, ID3D11DeviceContext *context, D3D11_USAGE usage,
        DXGI_FORMAT texture_format, DXGI_FORMAT view_format)
{
    static const char full_chain[] =
            "Texture2D t; SamplerState s;"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float2 q = float2(0.75, 0.75);"
            "float4 a = t.SampleLevel(s, q, 0);"
            "return float4(a.r, t.SampleLevel(s, q, 1).g,"
            "t.SampleLevel(s, q, 2).b, a.a); }";
    static const char rebased_chain[] =
            "Texture2D t; SamplerState s;"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float2 q = float2(0.75, 0.75);"
            "uint w, h, levels; t.GetDimensions(0, w, h, levels);"
            "float lod = t.CalculateLevelOfDetail(s, p.xy * 0.5);"
            "bool bad = w != 64 || h != 4 || levels != 2 || abs(lod - 1) > 0.015625;"
            "return float4(bad ? 1 : 0, t.SampleLevel(s, q, 0).g,"
            "t.SampleLevel(s, q, 1).b, t.Load(int3(24, 1, 1)).b); }";
    UINT red[129 * 9], green[64 * 4] = {}, blue[32 * 2] = {};
    const D3D11_TEXTURE2D_DESC td = {129, 9, 3, 1, texture_format,
            {1, 0}, usage, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    const D3D11_SUBRESOURCE_DATA data[] = {{red, 129 * 4, 0}, {green, 64 * 4, 0}, {blue, 32 * 4, 0}};
    ID3D11Texture2D *texture = NULL, *source = NULL;
    D3D11_SAMPLER_DESC sd = {};
    const bool bgrx = view_format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
    const bool bgr = bgrx || view_format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    const bool srgb = bgr || view_format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const UINT channel = srgb ? 128 : 255;
    const UINT decoded = srgb ? 55 : 255;
    for (UINT &texel : red) texel = (bgrx ? 0x22000000 : 0xff000000) | (channel << (bgr ? 16 : 0));
    green[3 * 64 + 48] = 0xff000000 | (channel << 8);
    blue[1 * 32 + 24] = 0xff000000 | (channel << (bgr ? 0 : 16));
    HRESULT hr = device->CreateTexture2D(&td, usage == D3D11_USAGE_IMMUTABLE ? data : NULL, &texture);
    ok(hr == S_OK, "Create NPOT mip chain (usage %u): %#lx\n", usage, hr);
    if (FAILED(hr)) return;

    if (usage == D3D11_USAGE_DEFAULT)
    {
        const D3D11_TEXTURE2D_DESC src_desc = {32, 2, 1, 1, td.Format,
                {1, 0}, D3D11_USAGE_DEFAULT, 0, 0, 0};
        hr = device->CreateTexture2D(&src_desc, &data[2], &source);
        ok(hr == S_OK, "Create single-level copy source: %#lx\n", hr);
        if (FAILED(hr)) { texture->Release(); return; }
        context->UpdateSubresource(texture, 0, NULL, red, data[0].SysMemPitch, 0);
        context->UpdateSubresource(texture, 1, NULL, green, data[1].SysMemPitch, 0);
        context->CopySubresourceRegion(texture, 2, 0, 0, 0, source, 0, NULL);
    }

    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    for (UINT first = 0; first < 2; ++first)
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        ID3D11ShaderResourceView *view = NULL;
        vd.Format = view_format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MostDetailedMip = first;
        vd.Texture2D.MipLevels = td.MipLevels - first;
        hr = device->CreateShaderResourceView(texture, &vd, &view);
        ok(hr == S_OK, "Create NPOT mip view at level %u: %#lx\n", first, hr);
        if (FAILED(hr)) continue;
        CheckShaderLod(device, context, view, first ? rebased_chain : full_chain,
                first ? decoded * 0x01010100 : 0xff000000 | decoded * 0x00010101, sd);
        view->Release();
    }
    if (source) source->Release();
    texture->Release();
}

START_TEST(native_mip2d_sampling)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestNativeMip2dSampling(device, context, D3D11_USAGE_IMMUTABLE,
                DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM);
        TestNativeMip2dSampling(device, context, D3D11_USAGE_DEFAULT,
                DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM);
        TestNativeMip2dSampling(device, context, D3D11_USAGE_IMMUTABLE,
                DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        TestNativeMip2dSampling(device, context, D3D11_USAGE_DEFAULT,
                DXGI_FORMAT_B8G8R8A8_TYPELESS, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
        TestNativeMip2dSampling(device, context, D3D11_USAGE_DEFAULT,
                DXGI_FORMAT_B8G8R8X8_TYPELESS, DXGI_FORMAT_B8G8R8X8_UNORM_SRGB);
    });
}

static void TestBgrxSrgbSrv(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char shader[] =
        "Texture2D t; SamplerState s;"
        "float4 main(float4 p : SV_Position) : SV_Target {"
        "float4 a = t.SampleLevel(s, float2(0.5,0.5), 0);"
        "float4 b = t.Load(int3(0,0,0)); return float4(a.r,b.b,b.a,a.a); }";
    const DXGI_FORMAT resources[] = {DXGI_FORMAT_B8G8R8X8_UNORM,
        DXGI_FORMAT_B8G8R8X8_UNORM_SRGB, DXGI_FORMAT_B8G8R8X8_TYPELESS};
    const UINT texel = 0x22804040;
    const D3D11_SUBRESOURCE_DATA data = {&texel, sizeof(texel), 0};
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    for (DXGI_FORMAT format : resources)
    {
        const bool srgb = format != DXGI_FORMAT_B8G8R8X8_UNORM;
        const D3D11_TEXTURE2D_DESC td = {1, 1, 1, 1, format, {1, 0},
            D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        ID3D11Texture2D *texture = NULL;
        ID3D11ShaderResourceView *view = NULL;
        HRESULT hr = device->CreateTexture2D(&td, &data, &texture);
        ok(hr == S_OK, "Create BGRX texture %#x: %#lx\n", format, hr);
        if (FAILED(hr)) continue;

        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = srgb ? DXGI_FORMAT_B8G8R8X8_UNORM_SRGB : format;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        hr = device->CreateShaderResourceView(texture, &vd, &view);
        ok(hr == S_OK, "Create BGRX view %#x on %#x: %#lx\n", vd.Format, format, hr);
        if (SUCCEEDED(hr))
        {
            CheckShaderLod(device, context, view, shader, srgb ? 0xffff0d37 : 0xffff4080, sampler);
            view->Release();
        }
        texture->Release();
    }
}

START_TEST(bgrx_srgb_srv)
{
    RunFeatureLevel11Test(TestBgrxSrgbSrv);
}

static void TestWideInterpolation(ID3D11Device *device, ID3D11DeviceContext *context)
{
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile)
    {
        skip("Shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }

    char fields[1024] = "", exports[2048] = "", errors[4096] = "";
    for (unsigned i = 0; i < 31; ++i)
    {
        snprintf(fields + strlen(fields), sizeof(fields) - strlen(fields), "float4 a%u:TEXCOORD%u;", i, i);
        snprintf(exports + strlen(exports), sizeof(exports) - strlen(exports),
                 "o.a%u=float4(%u,%u,%u,%u);", i, i + 1, i + 2, i + 3, i + 4);
        snprintf(errors + strlen(errors), sizeof(errors) - strlen(errors),
                 "e+=dot(abs(v.a%u-float4(%u,%u,%u,%u)),float4(1,1,1,1));", i, i + 1, i + 2, i + 3, i + 4);
    }
    char source[6144];
    snprintf(source, sizeof(source), "struct O{float4 p:SV_Position;%s};"
            "O main(uint id:SV_VertexID){O o;"
            "o.p=id<3?float4(4,4,0,1):float4(id==4?3:-1,id==5?-3:1,0,1);%s return o;}", fields, exports);
    ID3DBlob *vs = CompileTestShader(compile, source, "vs_5_0");
    snprintf(source, sizeof(source), "struct I{float4 p:SV_Position;%s};"
            "float4 main(I v,uint prim:SV_PrimitiveID):SV_Target{float e=abs(v.p.w-1);%s"
            "return float4(e<0.125,prim==1,0,1);}", fields, errors);
    ID3DBlob *ps = CompileTestShader(compile, source, "ps_5_0");
    if (vs && ps)
        TestSample(device, context, NULL, NULL, 0xff00ffff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                static_cast<const DWORD *>(ps->GetBufferPointer()), ps->GetBufferSize(),
                static_cast<const DWORD *>(vs->GetBufferPointer()), vs->GetBufferSize(),
                NULL, NULL, 0, 0, NULL, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 6);
    if (ps) ps->Release();
    if (vs) vs->Release();
    FreeLibrary(compiler);

    TestSample(device, context, NULL, "float4 main():SV_Target{return float4(0,0,1,1);}", 0xffff0000);
}

START_TEST(wide_interpolation)
{
    RunFeatureLevel11Test(TestWideInterpolation);
}

static void PutBlockField(BYTE (&block)[16], UINT &offset, UINT bits, UINT value)
{
    for (UINT i = 0; i < bits; ++i, ++offset)
        block[offset / 8] |= ((value >> i) & 1U) << (offset % 8);
}

static void TestBptcSampling(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char *const fetch[] = {
        "t.Load(int3(int2(p.xy)*4+1,0))",
        "t.SampleLevel(s,p.xy*0.5,0)",
    };
    static const struct
    {
        DXGI_FORMAT resource, view;
        UINT pixels[4];
    } cases[] = {
        {DXGI_FORMAT_BC6H_UF16, DXGI_FORMAT_BC6H_UF16, {0xff8080ff, 0xff80ff80, 0xffff8080, 0xff808080}},
        {DXGI_FORMAT_BC6H_TYPELESS, DXGI_FORMAT_BC6H_SF16, {0xff8080ff, 0xff800080, 0xffff8080, 0xff808080}},
        {DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_BC7_UNORM, {0xc0000080, 0xc0008000, 0xc0800000, 0xc0000000}},
        {DXGI_FORMAT_BC7_TYPELESS, DXGI_FORMAT_BC7_UNORM_SRGB, {0xc0000037, 0xc0003700, 0xc0370000, 0xc0000000}},
    };
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;

    for (const auto &c : cases)
    {
        const bool bc6 = c.view == DXGI_FORMAT_BC6H_UF16 || c.view == DXGI_FORMAT_BC6H_SF16;
        BYTE blocks[4][16] = {};
        for (UINT b = 0; b < 4; ++b)
        {
            UINT pos = 0;
            if (bc6)
            {
                // BC6H mode 11: two explicit RGB endpoints; all indices select endpoint 0.
                PutBlockField(blocks[b], pos, 5, 3);
                for (UINT endpoint = 0; endpoint < 2; ++endpoint)
                {
                    for (UINT channel = 0; channel < 3; ++channel)
                    {
                        UINT value = c.view == DXGI_FORMAT_BC6H_UF16 ? 1023 : (b == 1 ? 513 : 511);
                        PutBlockField(blocks[b], pos, 10, channel == b ? value : 0);
                    }
                }
            }
            else
            {
                // BC7 mode 6: both endpoint P-bits and all selectors are zero.
                PutBlockField(blocks[b], pos, 7, 64);
                for (UINT channel = 0; channel < 4; ++channel)
                {
                    UINT value = channel == 3 ? 96 : (channel == b ? 64 : 0);
                    PutBlockField(blocks[b], pos, 7, value);
                    PutBlockField(blocks[b], pos, 7, value);
                }
            }
        }

        const D3D11_TEXTURE2D_DESC td = {8, 8, 1, 1, c.resource, {1, 0},
            D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA data = {blocks, sizeof(blocks) / 2, 0};
        ID3D11Texture2D *texture = NULL;
        ID3D11ShaderResourceView *view = NULL;
        HRESULT hr = device->CreateTexture2D(&td, &data, &texture);
        ok(hr == S_OK, "Create BPTC texture %#x: %#lx\n", c.resource, hr);
        if (FAILED(hr)) continue;
        D3D11_TEXTURE2D_DESC staging_desc = td;
        staging_desc.Usage = D3D11_USAGE_STAGING;
        staging_desc.BindFlags = 0;
        staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D *staging = NULL;
        hr = device->CreateTexture2D(&staging_desc, NULL, &staging);
        ok(hr == S_OK, "Create BPTC staging texture %#x: %#lx\n", c.resource, hr);
        if (SUCCEEDED(hr))
        {
            D3D11_MAPPED_SUBRESOURCE map = {};
            context->CopyResource(staging, texture);
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map BPTC staging texture %#x: %#lx\n", c.resource, hr);
            if (SUCCEEDED(hr))
            {
                for (UINT y = 0; y < 2; ++y)
                {
                    const BYTE *row = static_cast<const BYTE *>(map.pData) + y * map.RowPitch;
                    ok(!memcmp(row, blocks[2 * y], data.SysMemPitch),
                       "BPTC format %#x changed compressed row %u during upload/copy\n", c.resource, y);
                }
                context->Unmap(staging, 0);
            }
            staging->Release();
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC vd = {};
        vd.Format = c.view;
        vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        vd.Texture2D.MipLevels = 1;
        hr = device->CreateShaderResourceView(texture, &vd, &view);
        ok(hr == S_OK, "Create BPTC view %#x: %#lx\n", c.view, hr);
        if (SUCCEEDED(hr))
        {
            for (UINT i = 0; i < ARRAYSIZE(fetch); ++i)
            {
                char source[256];
                trace("BPTC format %#x %s\n", c.view, i ? "SampleLevel" : "Load");
                snprintf(source, sizeof(source),
                         "Texture2D t; SamplerState s;"
                         "float4 main(float4 p:SV_Position):SV_Target{float4 a=%s;return %s;}",
                         fetch[i], bc6 ? "float4(a.rgb*0.5+0.5,a.a)" : "a");
                TestSample(device, context, view, source, 0, 1, ~0u,
                        DXGI_FORMAT_R8G8B8A8_UNORM, 2, 2, DXGI_FORMAT_UNKNOWN, 0, NULL,
                        "ps_4_0", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, c.pixels, &sampler);
            }
            view->Release();
        }
        texture->Release();
    }
}

static void TestBptcTransfers(ID3D11Device *device, ID3D11DeviceContext *context)
{
    enum { BlocksX = 13, BlocksY = 9, BlockBytes = 16 };
    BYTE initial[BlocksY][BlocksX][BlockBytes], expected[BlocksY][BlocksX][BlockBytes];
    BYTE patch[2][5][BlockBytes];
    HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
    char path[MAX_PATH] = {};
    if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)) < ARRAYSIZE(path) && path[0])
        trace("BC7 transfer UMD: %s\n", path);
    for (UINT y = 0; y < BlocksY; ++y)
        for (UINT x = 0; x < BlocksX; ++x)
        {
            memset(initial[y][x], y * BlocksX + x, BlockBytes);
            initial[y][x][0] = 0x40; // BC7 mode 6
        }
    memset(patch, 0x40, sizeof(patch));
    memcpy(expected, initial, sizeof(expected));
    for (UINT y = 0; y < 2; ++y)
        memcpy(expected[7 + y][7], patch[y], sizeof(patch[y]));
    for (UINT y = 0; y < 2; ++y)
        memcpy(expected[7 + y][0], expected[7 + y][7], sizeof(patch[y]));

    D3D11_TEXTURE2D_DESC desc = {BlocksX * 4, BlocksY * 4, 1, 1, DXGI_FORMAT_BC7_UNORM,
        {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE, 0};
    D3D11_SUBRESOURCE_DATA data = {initial, sizeof(initial[0]), 0};
    ID3D11Texture2D *staging = NULL, *src = NULL, *dst = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, &data, &staging);
    ok(hr == S_OK, "Create BC7 transfer staging resource: %#lx\n", hr);
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = 0;
    if (SUCCEEDED(hr))
    {
        hr = device->CreateTexture2D(&desc, NULL, &src);
        ok(hr == S_OK, "Create BC7 transfer source: %#lx\n", hr);
    }
    if (SUCCEEDED(hr))
    {
        hr = device->CreateTexture2D(&desc, NULL, &dst);
        ok(hr == S_OK, "Create BC7 transfer destination: %#lx\n", hr);
    }
    if (SUCCEEDED(hr))
    {
        const D3D11_BOX box = {28, 28, 0, 48, 36, 1};
        D3D11_MAPPED_SUBRESOURCE map = {};
        context->CopyResource(src, staging);
        context->UpdateSubresource(src, 0, &box, patch, sizeof(patch[0]), 0);
        context->CopyResource(dst, src);
        context->CopySubresourceRegion(dst, 0, 0, 28, 0, src, 0, &box);
        context->CopyResource(staging, dst);
        hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
        ok(hr == S_OK, "Map BC7 transfer staging resource: %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            for (UINT y = 0; y < BlocksY; ++y)
            {
                const BYTE *row = static_cast<const BYTE *>(map.pData) + y * map.RowPitch;
                ok(!memcmp(row, expected[y], sizeof(expected[y])), "BC7 transfer changed block row %u\n", y);
            }
            context->Unmap(staging, 0);
        }
    }
    if (dst) dst->Release();
    if (src) src->Release();
    if (staging) staging->Release();
}

START_TEST(bptc_transfer)
{
    RunFeatureLevel11Test(TestBptcTransfers);
}

static void TestBcBlockCopies(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const struct
    {
        DXGI_FORMAT bc, raw;
        UINT block_bytes;
    } cases[] = {
        {DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_R32G32_UINT, 8},
        {DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_R32G32B32A32_UINT, 16},
    };
    enum { W = 13, H = 9 };

    for (const auto &c : cases)
    {
        BYTE initial[H][W * 16] = {}, expected[H][W * 16];
        for (UINT y = 0; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
            {
                BYTE *block = initial[y] + x * c.block_bytes;
                memset(block, y * W + x, c.block_bytes);
                if (c.block_bytes == 16) block[0] = 0x40;
            }
        memcpy(expected, initial, sizeof(expected));
        for (UINT y = 0; y < 2; ++y)
            memcpy(expected[7 + y] + 7 * c.block_bytes, initial[2 + y] + 3 * c.block_bytes,
                   5 * c.block_bytes);

        D3D11_TEXTURE2D_DESC desc = {W * 4, H * 4, 1, 1, c.bc, {1, 0},
            D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA data = {initial, sizeof(initial[0]), 0};
        ID3D11Texture2D *bc = NULL, *staging = NULL, *raw = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, &data, &bc);
        ok(hr == S_OK, "Create BC texture %#x: %#lx\n", c.bc, hr);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(hr))
        {
            hr = device->CreateTexture2D(&desc, NULL, &staging);
            ok(hr == S_OK, "Create BC staging texture %#x: %#lx\n", c.bc, hr);
        }
        desc.Format = c.raw;
        desc.Width = W;
        desc.Height = H;
        if (SUCCEEDED(hr))
        {
            hr = device->CreateTexture2D(&desc, NULL, &raw);
            ok(hr == S_OK, "Create raw alias texture %#x: %#lx\n", c.raw, hr);
        }
        if (SUCCEEDED(hr))
        {
            const D3D11_BOX box = {3, 2, 0, 8, 4, 1};
            D3D11_MAPPED_SUBRESOURCE map = {};
            context->CopyResource(raw, bc);
            hr = context->Map(raw, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map raw alias %#x: %#lx\n", c.raw, hr);
            if (SUCCEEDED(hr))
            {
                for (UINT y = 0; y < H; ++y)
                    ok(!memcmp(static_cast<const BYTE *>(map.pData) + y * map.RowPitch, initial[y],
                               W * c.block_bytes), "BC %#x to raw mismatch in row %u\n", c.bc, y);
                context->Unmap(raw, 0);
            }
            context->CopySubresourceRegion(bc, 0, 28, 28, 0, raw, 0, &box);
            context->CopyResource(staging, bc);
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map BC staging %#x: %#lx\n", c.bc, hr);
            if (SUCCEEDED(hr))
            {
                for (UINT y = 0; y < H; ++y)
                    ok(!memcmp(static_cast<const BYTE *>(map.pData) + y * map.RowPitch, expected[y],
                               W * c.block_bytes), "Raw to BC %#x mismatch in row %u\n", c.bc, y);
                context->Unmap(staging, 0);
            }
        }
        if (raw) raw->Release();
        if (staging) staging->Release();
        if (bc) bc->Release();
    }
}

START_TEST(bc_block_copy)
{
    RunFeatureLevel11Test(TestBcBlockCopies);
}

static void TestBcSampling(ID3D11Device *device, ID3D11DeviceContext *context, bool resource_clamp)
{
    static const struct
    {
        DXGI_FORMAT format;
        UINT bytes, pixels[4];
    } cases[] = {
        {DXGI_FORMAT_BC1_UNORM, 8, {0xff0000ff, 0xff00ff00, 0xffff0000, 0xffffffff}},
        {DXGI_FORMAT_BC2_UNORM, 16, {0x110000ff, 0x7700ff00, 0xbbff0000, 0xffffffff}},
        {DXGI_FORMAT_BC3_UNORM, 16, {0x110000ff, 0x7700ff00, 0xbbff0000, 0xffffffff}},
        {DXGI_FORMAT_BC4_UNORM, 8, {0xff000011, 0xff000077, 0xff0000bb, 0xff0000ff}},
        {DXGI_FORMAT_BC5_UNORM, 16, {0xff00ff11, 0xff00bb77, 0xff0077bb, 0xff0011ff}},
    };
    static const USHORT rgb565[] = {0xf800, 0x07e0, 0x001f, 0xffff};
    static const BYTE scalar[] = {0x11, 0x77, 0xbb, 0xff};
    static const char *const shaders[] = {
        "Texture2D t; float4 main(float4 p:SV_Position):SV_Target{return t.Load(int3(int2(p.xy)*4+1,0));}",
        "Texture2D t; SamplerState s; float4 main(float4 p:SV_Position):SV_Target{return t.SampleLevel(s,p.xy*0.5,0);}",
    };

    D3D11_SAMPLER_DESC point = {};
    point.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    point.AddressU = point.AddressV = point.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    point.ComparisonFunc = D3D11_COMPARISON_NEVER;
    point.MaxLOD = D3D11_FLOAT32_MAX;
    for (const auto &c : cases)
    {
        if (resource_clamp && c.format != DXGI_FORMAT_BC1_UNORM && c.format != DXGI_FORMAT_BC4_UNORM)
            continue;
        BYTE blocks[64] = {};
        for (UINT i = 0; i < 4; ++i)
        {
            BYTE *block = blocks + i * c.bytes;
            if (c.format == DXGI_FORMAT_BC4_UNORM || c.format == DXGI_FORMAT_BC5_UNORM)
            {
                block[0] = scalar[i];
                if (c.format == DXGI_FORMAT_BC5_UNORM)
                    block[8] = scalar[3 - i];
            }
            else
            {
                BYTE *color = block + c.bytes - 8;
                color[0] = (BYTE)rgb565[i];
                color[1] = (BYTE)(rgb565[i] >> 8);
                if (c.format == DXGI_FORMAT_BC2_UNORM)
                    memset(block, scalar[i], 8);
                else if (c.format == DXGI_FORMAT_BC3_UNORM)
                    block[0] = scalar[i];
            }
        }

        const D3D11_TEXTURE2D_DESC desc = {8, 8, 1, 1, c.format, {1, 0},
            resource_clamp ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0,
            resource_clamp ? D3D11_RESOURCE_MISC_RESOURCE_CLAMP : 0u};
        const D3D11_SUBRESOURCE_DATA data = {blocks, 2 * c.bytes, 0};
        ID3D11Texture2D *texture = NULL;
        ID3D11ShaderResourceView *view = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, &data, &texture);
        ok(hr == S_OK, "Create BC texture %#x: %#lx\n", c.format, hr);
        if (FAILED(hr)) continue;
        hr = device->CreateShaderResourceView(texture, NULL, &view);
        ok(hr == S_OK, "Create BC view %#x: %#lx\n", c.format, hr);
        if (SUCCEEDED(hr))
        {
            const FLOAT clamps[] = {0.0f, 0.25f, 0.0f};
            const UINT empty = c.format == DXGI_FORMAT_BC4_UNORM ? 0xff000000 : 0;
            const UINT empty_pixels[] = {empty, empty, empty, empty};
            for (UINT pass = 0; pass < (resource_clamp ? ARRAYSIZE(clamps) : 1u); ++pass)
            {
                if (resource_clamp)
                    context->SetResourceMinLOD(texture, clamps[pass]);
                for (UINT op = 0; op < ARRAYSIZE(shaders); ++op)
                {
                    trace("BC format %#x %s MinLOD %.2f\n", c.format, op ? "SampleLevel" : "Load", clamps[pass]);
                    TestSample(device, context, view, shaders[op], 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                               2, 2, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                               NULL, 0, NULL, 0, clamps[pass] > 0.0f ? empty_pixels : c.pixels, &point);
                }
            }
            view->Release();
        }
        texture->Release();
    }
}

START_TEST(bc_sampling)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestBcSampling(device, context, false);
    });
}

START_TEST(bptc_sampling)
{
    RunFeatureLevel11Test(TestBptcSampling);
}

static void TestSamplerAnisotropy(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] =
            "Texture2D t; SamplerState s;"
            "float4 main(float4 p : SV_Position) : SV_Target {"
            "float r = t.SampleGrad(s, float2(0.5, 0.5), float2(0.25, 0), float2(0, 0.015625)).x;"
            "return float4(r > 0.5 ? 1.0 : 0.0, 0, 0, 1); }";
    UINT fine[64 * 64], coarse[8 * 8] = {};
    D3D11_SUBRESOURCE_DATA data[5] = {};
    D3D11_TEXTURE2D_DESC td = {64, 64, ARRAYSIZE(data), 1, DXGI_FORMAT_R8G8B8A8_UNORM,
            {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    ID3D11ShaderResourceView *view = NULL;
    for (UINT &texel : fine) texel = 0xff0000ff;
    for (UINT mip = 0; mip < ARRAYSIZE(data); ++mip)
        data[mip] = {mip < 3 ? fine : coarse, (64u >> mip) * static_cast<UINT>(sizeof(UINT)), 0};

    HRESULT hr = device->CreateTexture2D(&td, data, &texture);
    ok(hr == S_OK, "Create anisotropy mip chain: %#lx\n", hr);
    if (FAILED(hr)) return;
    hr = device->CreateShaderResourceView(texture, NULL, &view);
    ok(hr == S_OK, "Create anisotropy mip view: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_ANISOTROPIC;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        sd.MaxAnisotropy = 1;
        CheckShaderLod(device, context, view, source, 0xff000000, sd);
        sd.MaxAnisotropy = 16;
        CheckShaderLod(device, context, view, source, 0xff0000ff, sd);
        view->Release();
    }
    texture->Release();
}

static void TestComputeSamplerBorders(ID3D11Device *device, ID3D11DeviceContext *context,
        ID3D11ShaderResourceView *texture, ID3D11SamplerState **samplers)
{
    static const char source[] = "Texture2D t; SamplerState a:register(s0), b:register(s1);"
        "RWByteAddressBuffer dst; [numthreads(1,1,1)] void main(){float2 uv=float2(-0.5,0.5);"
        "dst.Store4(0,asuint(t.SampleLevel(a,uv,0))); dst.Store4(16,asuint(t.SampleLevel(b,uv,0)));}";
    const FLOAT expected[][4] = {{0.25f, 0.5f, 0.75f, 1.0f}, {0.75f, 0.25f, 0.5f, 0.0f}};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3DBlob *code = NULL, *errors = NULL;
    ID3D11ComputeShader *shader = NULL;
    ID3D11Buffer *buffer = NULL, *staging[2] = {};
    ID3D11UnorderedAccessView *uav = NULL;
    D3D11_BUFFER_DESC desc = {sizeof(expected), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
        0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    const UINT poison[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    const D3D11_SUBRESOURCE_DATA initial = {poison, 0, 0};
    if (!compile)
    {
        skip("Compute shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }
    HRESULT hr = compile(source, sizeof(source) - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &code, &errors);
    ok(hr == S_OK && code, "Compile border CS: %#lx %s\n", hr,
            errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
    if (FAILED(hr) || !code) goto cleanup;
    hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &shader);
    ok(hr == S_OK, "Create border CS: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateBuffer(&desc, &initial, &buffer);
    ok(hr == S_OK, "Create border CS output: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = ARRAYSIZE(poison);
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    hr = device->CreateUnorderedAccessView(buffer, &view, &uav);
    ok(hr == S_OK, "Create border CS output view: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto &dst : staging)
    {
        hr = device->CreateBuffer(&desc, NULL, &dst);
        ok(hr == S_OK, "Create border CS readback: %#lx\n", hr);
        if (FAILED(hr)) goto cleanup;
    }

    for (UINT i = 0; i < ARRAYSIZE(staging); ++i)
    {
        ID3D11SamplerState *ordered[] = {samplers[i], samplers[1 - i]};
        context->CSSetShader(shader, NULL, 0);
        context->CSSetShaderResources(0, 1, &texture);
        context->CSSetSamplers(0, ARRAYSIZE(ordered), ordered);
        context->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
        context->Dispatch(1, 1, 1);
        context->ClearState();
        context->CopyResource(staging[i], buffer);
    }
    for (UINT i = 0; i < ARRAYSIZE(staging); ++i)
    {
        D3D11_MAPPED_SUBRESOURCE map = {};
        hr = context->Map(staging[i], 0, D3D11_MAP_READ, 0, &map);
        ok(hr == S_OK, "Map border CS dispatch %u: %#lx\n", i, hr);
        if (FAILED(hr)) continue;
        const UINT *actual = static_cast<const UINT *>(map.pData);
        for (UINT slot = 0; slot < 2; ++slot)
            for (UINT channel = 0; channel < 4; ++channel)
            {
                UINT bits;
                memcpy(&bits, &expected[i ^ slot][channel], sizeof(bits));
                ok(actual[slot * 4 + channel] == bits,
                        "Border CS dispatch %u sampler %u channel %u: %#x expected %#x\n",
                        i, slot, channel, actual[slot * 4 + channel], bits);
            }
        context->Unmap(staging[i], 0);
    }

cleanup:
    for (auto dst : staging) if (dst) dst->Release();
    if (uav) uav->Release();
    if (buffer) buffer->Release();
    if (shader) shader->Release();
    if (errors) errors->Release();
    if (code) code->Release();
    FreeLibrary(compiler);
}

static void TestSamplerBorderColors(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char source[] = "Texture2D t; SamplerState s;"
        "float4 main():SV_Target{return t.SampleLevel(s,float2(-0.5,0.5),0);}";
    static const char dual[] = "Texture2D t; SamplerState a:register(s0), b:register(s1);"
        "float4 main():SV_Target{float2 uv=float2(-0.5,0.5);"
        "return float4(t.SampleLevel(a,uv,0).rg,t.SampleLevel(b,uv,0).rg);}";
    static const struct
    {
        D3D11_TEXTURE_ADDRESS_MODE mode;
        float color[4];
        UINT expected;
    } cases[] = {
        {D3D11_TEXTURE_ADDRESS_BORDER, {0.25f, 0.5f, 0.75f, 1.0f}, 0xffbf8040},
        {D3D11_TEXTURE_ADDRESS_BORDER, {0.75f, 0.25f, 0.5f, 0.0f}, 0x008040bf},
        {D3D11_TEXTURE_ADDRESS_BORDER, {1.0f, 1.0f, 1.0f, 1.0f}, 0xffffffff},
        {D3D11_TEXTURE_ADDRESS_CLAMP,  {0.25f, 0.5f, 0.75f, 1.0f}, 0xff00ff00},
    };
    const UINT pixel = 0xff00ff00;
    const D3D11_SUBRESOURCE_DATA data = {&pixel, sizeof(pixel), 0};
    const D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
        D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    ID3D11ShaderResourceView *view = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, &data, &texture);
    ok(hr == S_OK, "Create border color texture: %#lx\n", hr);
    if (FAILED(hr)) return;
    hr = device->CreateShaderResourceView(texture, NULL, &view);
    ok(hr == S_OK, "Create border color view: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        D3D11_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        for (const auto &c : cases)
        {
            sampler.AddressU = c.mode;
            memcpy(sampler.BorderColor, c.color, sizeof(c.color));
            CheckShaderLod(device, context, view, source, c.expected, sampler);
        }
        ID3D11SamplerState *states[2] = {};
        D3D11_SAMPLER_DESC first = sampler;
        first.AddressU = sampler.AddressU = D3D11_TEXTURE_ADDRESS_BORDER;
        memcpy(first.BorderColor, cases[0].color, sizeof(first.BorderColor));
        memcpy(sampler.BorderColor, cases[1].color, sizeof(sampler.BorderColor));
        hr = device->CreateSamplerState(&first, &states[0]);
        ok(hr == S_OK, "Create first border sampler: %#lx\n", hr);
        hr = device->CreateSamplerState(&sampler, &states[1]);
        ok(hr == S_OK, "Create second border sampler: %#lx\n", hr);
        if (states[0] && states[1])
        {
            const UINT expected = 0x40bf8040;
            TestSample(device, context, view, dual, expected, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0,
                    &expected, &first, 0, 0, NULL, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, states[1]);
            TestComputeSamplerBorders(device, context, view, states);
        }
        for (auto state : states) if (state) state->Release();
        view->Release();
    }
    texture->Release();
}

START_TEST(sampler_border_color)
{
    RunFeatureLevel11Test(TestSamplerBorderColors);
}

START_TEST(sampler_anisotropy)
{
    RunFeatureLevel11Test(TestSamplerAnisotropy);
}

static bool CreateBindingConstants(ID3D11Device *device, SampleVertexBindings &constants)
{
    static const FLOAT low[] = {1, 0, 0, 1, 1, 0, 0, 1};
    static const FLOAT high[] = {0, 1, 0, 1, 0, 0, 1, 1};
    D3D11_BUFFER_DESC desc = {sizeof(low), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SUBRESOURCE_DATA init = {low, 0, 0};
    HRESULT hr = device->CreateBuffer(&desc, &init, &constants.low);
    ok(hr == S_OK, "Create b0 buffer: %#lx\n", hr);
    if (FAILED(hr)) return false;
    init.pSysMem = high;
    hr = device->CreateBuffer(&desc, &init, &constants.high);
    ok(hr == S_OK, "Create b13 buffer: %#lx\n", hr);
    if (FAILED(hr))
    {
        constants.low->Release();
        constants.low = NULL;
        return false;
    }
    return true;
}

static void TestConstantBufferSlots(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs[] =
            "cbuffer L : register(b0) { float4 lowValue; };"
            "cbuffer H : register(b13) { float4 highValue; };"
            "struct O { float4 p : SV_Position; float ok : TEXCOORD; };"
            "O main(uint id : SV_VertexID) {"
            "O o; o.p = float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0, 1);"
            "o.ok = lowValue.r == 1 && highValue.g == 1 ? 1.0 : 0.0; return o; }";
    static const char ps[] =
            "cbuffer L : register(b0) { float4 lowValue; };"
            "cbuffer H : register(b13) { float4 colors[2]; };"
            "float4 main(float4 p : SV_Position, float state : TEXCOORD) : SV_Target {"
            "return state > .5 && lowValue.r == 1 ? colors[(uint)p.x] : float4(1,0,0,1); }";
    const UINT pixels[] = {0xff00ff00, 0xffff0000};
    SampleVertexBindings constants = {vs, NULL, NULL, NULL, NULL};
    if (!CreateBindingConstants(device, constants))
        return;
    TestSample(device, context, NULL, ps, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 2, 1,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
            NULL, 0, NULL, 0, pixels, NULL, 0, 0, &constants);
    constants.high->Release();
    constants.low->Release();
}

START_TEST(constant_buffer_slots)
{
    RunFeatureLevel11Test(TestConstantBufferSlots);
}

static void TestComputeBindingSlots(ID3D11Device *device, ID3D11DeviceContext *context,
        ID3D11ShaderResourceView *texture, ID3D11SamplerState *sampler)
{
    static const char source[] =
            "Texture2D t : register(t127); SamplerState s : register(s15);"
            "cbuffer L : register(b0) { float4 lowValue[2]; };"
            "cbuffer H : register(b13) { float4 highValue[2]; };"
            "RWByteAddressBuffer result : register(u0);"
            "[numthreads(1,1,1)] void main() {"
            "float4 col = t.SampleLevel(s, float2(1.25, 0.5), 0);"
            "result.Store(0, (uint)(col.r + 2 * col.g + lowValue[0].r + 4 * highValue[1].b)); }";
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile)
    {
        skip("Compute shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }

    ID3D11ComputeShader *shader = NULL;
    ID3D11Buffer *result = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    ID3DBlob *code = NULL;
    UINT poison = ~0u;
    D3D11_SUBRESOURCE_DATA initial = {&poison, 0, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    D3D11_BUFFER_DESC desc = {sizeof(UINT), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
                            0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_MAPPED_SUBRESOURCE map = {};
    SampleVertexBindings constants = {};

    HRESULT hr = compile(source, sizeof(source) - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &code, NULL);
    ok(hr == S_OK, "Compile t127/s15 compute shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &shader);
    ok(hr == S_OK, "Create t127/s15 compute shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateBuffer(&desc, &initial, &result);
    ok(hr == S_OK, "Create compute output buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = 1;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    hr = device->CreateUnorderedAccessView(result, &view, &uav);
    ok(hr == S_OK, "Create compute output view: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateBuffer(&desc, NULL, &staging);
    ok(hr == S_OK, "Create compute readback buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    if (!CreateBindingConstants(device, constants)) goto cleanup;

    context->CSSetShader(shader, NULL, 0);
    context->CSSetConstantBuffers(0, 1, &constants.low);
    context->CSSetConstantBuffers(13, 1, &constants.high);
    context->CSSetShaderResources(127, 1, &texture);
    context->CSSetSamplers(15, 1, &sampler);
    context->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
    context->Dispatch(1, 1, 1);
    context->ClearState();
    context->CopyResource(staging, result);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map t127/s15 compute result: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        UINT value = *static_cast<const UINT *>(map.pData);
        ok(value == 6, "Compute t127/s15/b13 returned %#x, expected 6\n", value);
        context->Unmap(staging, 0);
    }

cleanup:
    if (constants.high) constants.high->Release();
    if (constants.low) constants.low->Release();
    if (staging) staging->Release();
    if (uav) uav->Release();
    if (result) result->Release();
    if (shader) shader->Release();
    if (code) code->Release();
    FreeLibrary(compiler);
}

static void TestShaderBindingSlots(ID3D11Device *device, ID3D11DeviceContext *context, bool compute)
{
    static const char source[] =
            "Texture2D low : register(t0); Texture2D nearHigh : register(t7); Texture2D tex : register(t127);"
            "SamplerState defaultSampler : register(s0); SamplerState wrap : register(s15);"
            "float4 main() : SV_Target {"
            "uint w0, h0, w7, h7; low.GetDimensions(w0, h0); nearHigh.GetDimensions(w7, h7);"
            "float2 uv = float2(1.25, 0.5);"
            "return float4(tex.SampleLevel(wrap, uv, 0).r, tex.SampleLevel(defaultSampler, uv, 0).g,"
            "(w0 | h0 | w7 | h7) != 0, 1); }";
    const UINT texels[] = {0xff0000ff, 0xff00ff00};
    const D3D11_SUBRESOURCE_DATA initial = {texels, sizeof(texels), 0};
    const D3D11_TEXTURE2D_DESC desc = {2, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0},
            D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, &initial, &texture);
    ok(hr == S_OK, "Create t127 texture: %#lx\n", hr);
    if (FAILED(hr)) return;
    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateShaderResourceView(texture, NULL, &view);
    texture->Release();
    ok(hr == S_OK, "Create t127 view: %#lx\n", hr);
    if (FAILED(hr)) return;

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (compute)
    {
        ID3D11SamplerState *sampler = NULL;
        hr = device->CreateSamplerState(&sd, &sampler);
        ok(hr == S_OK, "Create s15 for compute: %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            TestComputeBindingSlots(device, context, view, sampler);
            sampler->Release();
        }
    }
    else
        TestSample(device, context, view, source, 0xff00ffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, &sd, 127, 15);
    view->Release();
}

START_TEST(shader_binding_slots)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestShaderBindingSlots(device, context, false);
    });
}

static void TestVertexTextureBindings(ID3D11Device *device, ID3D11DeviceContext *context)
{
    const char *vs = "Texture2D<float4> t : register(t127); SamplerState s : register(s15);"
            "struct O {float4 p : SV_Position; float3 c : TEXCOORD0;};"
            "O main(uint id : SV_VertexID) {"
            " O o; o.p=float4(id == 1 ? 3.0 : -1.0,id == 2 ? -3.0 : 1.0,0,1);"
            " uint w,h; t.GetDimensions(w,h);"
            " float4 ld=t.Load(int3(1,0,0)); float4 smp=t.SampleLevel(s,float2(1.25,.5),0);"
            " o.c=float3(ld.r,smp.g,w==2 && h==1 ? 3.0 : 1.0); return o;}";
    const char *ps = "Texture2D<float4> t : register(t127); SamplerState s : register(s15);"
            "float4 main(float4 p : SV_Position,float3 v : TEXCOORD0) : SV_Target {"
            " float b=t.SampleLevel(s,float2(1.25,p.y),0).b; return float4(v.xy*b,b,.25+.25*v.z);}";
    const char *shared_vs = "Texture2D<float4> t : register(t0); SamplerState s : register(s0);"
            "struct O {float4 p : SV_Position; float2 c : TEXCOORD0;};"
            "O main(uint id : SV_VertexID) {"
            " O o; o.p=float4(id == 1 ? 3.0 : -1.0,id == 2 ? -3.0 : 1.0,0,1);"
            " o.c=float2(t.Load(int3(1,0,0)).r,t.SampleLevel(s,float2(1.25,.5),0).g); return o;}";
    const char *alias_vs = "Texture2D<float4> t : register(t0);"
            "SamplerState a : register(s0); SamplerState b : register(s1);"
            "struct O {float4 p : SV_Position; float2 c : TEXCOORD0;};"
            "O main(uint id : SV_VertexID) {"
            " O o; o.p=float4(id == 1 ? 3.0 : -1.0,id == 2 ? -3.0 : 1.0,0,1);"
            " o.c=float2(t.SampleLevel(a,float2(1.25,.5),0).g,"
            " t.SampleLevel(b,float2(1.25,.5),0).g); return o;}";
    const char *alias_srv_vs = "Texture2D<float4> a : register(t0); Texture2D<float4> b : register(t1);"
            "struct O {float4 p : SV_Position; float2 c : TEXCOORD0;};"
            "O main(uint id : SV_VertexID) {"
            " O o; o.p=float4(id == 1 ? 3.0 : -1.0,id == 2 ? -3.0 : 1.0,0,1);"
            " o.c=float2(a.Load(int3(1,0,0)).r,b.Load(int3(0,0,0)).g); return o;}";
    const char *shared_ps =
            "Texture2D<float4> a:register(t0); Texture2D<float4> b:register(t1);"
            "Texture2D<float4> c:register(t2); Texture2D<float4> d:register(t3);"
            "Texture2D<float4> e:register(t4); Texture2D<float4> f:register(t5);"
            "Texture2D<float4> g:register(t6); Texture2D<float4> h:register(t7);"
            "SamplerState p:register(s0); SamplerState q:register(s1);"
            "SamplerState r:register(s2); SamplerState s:register(s3);"
            "float4 main(float4 pos : SV_Position, float2 v : TEXCOORD0) : SV_Target {"
            " float2 uv=float2(1.25,pos.y);"
            " float k=a.SampleLevel(p,uv,0).g+b.SampleLevel(q,uv,0).g+c.SampleLevel(r,uv,0).g+d.SampleLevel(s,uv,0).g"
            "       +e.SampleLevel(p,uv,0).g+f.SampleLevel(q,uv,0).g+g.SampleLevel(r,uv,0).g+h.SampleLevel(s,uv,0).g;"
            " return float4(v.x, v.y, k*.125, 1);}";
    const UINT pixels[2][2] = {{0xff00ff00, 0xff0000ff}, {0xff000000, 0xffff0000}};
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 2; desc.Height = desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ID3D11ShaderResourceView *views[2] = {};
    ID3D11ShaderResourceView *equivalent_view = NULL;
    for (UINT i = 0; i < ARRAYSIZE(views); ++i)
    {
        D3D11_SUBRESOURCE_DATA data = {pixels[i], sizeof(pixels[i]), 0};
        ID3D11Texture2D *texture = NULL;
        HRESULT hr = device->CreateTexture2D(&desc, &data, &texture);
        ok(hr == S_OK, "Create stage %u texture: %#lx\n", i, hr);
        if (texture)
        {
            hr = device->CreateShaderResourceView(texture, NULL, &views[i]);
            ok(hr == S_OK, "Create stage %u SRV: %#lx\n", i, hr);
            if (i == 0 && views[i])
            {
                D3D11_SHADER_RESOURCE_VIEW_DESC view_desc;
                views[i]->GetDesc(&view_desc);
                hr = device->CreateShaderResourceView(texture, &view_desc, &equivalent_view);
                ok(hr == S_OK, "Create equivalent VS SRV: %#lx\n", hr);
            }
            texture->Release();
        }
    }
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11SamplerState *wrap = NULL;
    HRESULT hr = device->CreateSamplerState(&sd, &wrap);
    ok(hr == S_OK, "Create VS wrap sampler: %#lx\n", hr);
    if (views[0] && views[1] && wrap)
    {
        SampleVertexBindings bindings = {vs, NULL, NULL, views[0], wrap};
        TestSample(device, context, views[1], ps, 0xffffffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, NULL, 127, 15, &bindings);
        bindings.view = NULL;
        TestSample(device, context, views[1], ps, 0x80ff0000, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, NULL, 127, 15, &bindings);
        SampleVertexBindings shared = {shared_vs, NULL, NULL, views[0], wrap, 8, 4};
        TestSample(device, context, views[0], shared_ps, 0xffffffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared);
        shared.last_pixel_view = views[1];
        trace("Share the VS SRV with an earlier PS slot instead of conflicting with t7\n");
        TestSample(device, context, views[0], shared_ps, 0xffdfffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared);
        if (equivalent_view)
        {
            shared.view = equivalent_view;
            trace("Remap an equivalent VS texture view to an earlier PS slot in the full table\n");
            TestSample(device, context, views[0], shared_ps, 0xffdfffff, 1, ~0u, desc.Format, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared);
            shared.view = views[0];
        }

        D3D11_SAMPLER_DESC clamp_desc = sd;
        clamp_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        ID3D11SamplerState *clamp = NULL;
        hr = device->CreateSamplerState(&clamp_desc, &clamp);
        ok(hr == S_OK, "Create alternate PS sampler: %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            shared.last_pixel_view = NULL;
            shared.last_pixel_sampler = clamp;
            trace("Share the VS sampler with an earlier PS slot instead of conflicting with s3\n");
            TestSample(device, context, views[0], shared_ps, 0xffbfffff, 1, ~0u, desc.Format, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared);
            shared.vertex_source = alias_vs;
            shared.vertex_sampler_count = 2;
            shared.last_pixel_sampler_count = 3;
            trace("Share one PS sampler between two equivalent VS bindings\n");
            TestSample(device, context, views[0], shared_ps, 0xff40ffff, 1, ~0u, desc.Format, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared);
            clamp->Release();
        }
        SampleVertexBindings shared_srv = {alias_srv_vs, NULL, NULL, views[0], wrap, 8, 4};
        shared_srv.last_pixel_view = views[1];
        shared_srv.vertex_srv_count = 2;
        shared_srv.last_pixel_view_count = 7;
        trace("Share one PS texture SRV between two equivalent VS bindings\n");
        TestSample(device, context, views[0], shared_ps, 0xff20ffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, &sd, 0, 0, &shared_srv);
    }
    if (wrap) wrap->Release();
    if (equivalent_view) equivalent_view->Release();
    for (UINT i = 0; i < ARRAYSIZE(views); ++i)
        if (views[i]) views[i]->Release();
}

static void TestSeparateVertexTextureBindings(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs[] =
            "Texture2D<float4> t : register(t0); SamplerState s : register(s0);"
            "struct O { float4 p : SV_Position; float2 c : TEXCOORD0; };"
            "O main(uint id : SV_VertexID) { O o;"
            " o.p=float4(id==1 ? 3.0 : -1.0,id==2 ? -3.0 : 1.0,0,1);"
            " o.c=float2(t.Load(int3(1,0,0)).r,t.SampleLevel(s,float2(.25,.5),0).g); return o; }";
    static const char ps[] =
            "Texture2D<float4> a:register(t0); Texture2D<float4> b:register(t1);"
            "Texture2D<float4> c:register(t2); Texture2D<float4> d:register(t3);"
            "Texture2D<float4> e:register(t4); Texture2D<float4> f:register(t5);"
            "Texture2D<float4> g:register(t6); Texture2D<float4> h:register(t7);"
            "SamplerState s : register(s0);"
            "float4 main(float4 pos : SV_Position, float2 v : TEXCOORD0) : SV_Target {"
            " float2 uv=float2(.75,pos.y);"
            " float p=a.SampleLevel(s,uv,0).r*b.SampleLevel(s,uv,0).r*c.SampleLevel(s,uv,0).r*d.SampleLevel(s,uv,0).r"
            "        *e.SampleLevel(s,uv,0).r*f.SampleLevel(s,uv,0).r*g.SampleLevel(s,uv,0).r*h.SampleLevel(s,uv,0).r;"
            " return float4(v.x*p,v.y,0,1); }";
    ID3D11ShaderResourceView *views[10] = {}, *pixel_views[8];
    ID3D11SamplerState *sampler = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_SAMPLER_DESC sd = {};

    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Width = 2;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    HRESULT hr = device->CreateSamplerState(&sd, &sampler);
    ok(hr == S_OK, "Create private split SRV sampler: %#lx\n", hr);
    for (UINT i = 0; sampler && i < ARRAYSIZE(views); ++i)
    {
        const UINT pixels[] = {i == 9 ? 0xff000000u : 0xff00ff00u, i == 9 ? 0xff000000u : 0xff0000ffu};
        const D3D11_SUBRESOURCE_DATA data = {pixels, sizeof(pixels), 0};
        ID3D11Texture2D *texture = NULL;
        hr = device->CreateTexture2D(&desc, &data, &texture);
        ok(hr == S_OK, "Create split SRV texture %u: %#lx\n", i, hr);
        if (!texture)
            break;
        hr = device->CreateShaderResourceView(texture, NULL, &views[i]);
        texture->Release();
        ok(hr == S_OK, "Create split SRV view %u: %#lx\n", i, hr);
        if (!views[i])
            break;
    }
    if (views[9])
    {
        SampleVertexBindings bindings = {vs, NULL, NULL, views[8], sampler, 8};
        bindings.pixel_views = pixel_views;
        // Use the same shaders and texels without forcing a split descriptor table.
        for (UINT i = 0; i < ARRAYSIZE(pixel_views); ++i)
            pixel_views[i] = views[i];
        bindings.view = views[0];
        trace("Nine-view shader control using a shared VS/PS view\n");
        TestSample(device, context, views[0], ps, 0xff00ffff, 1, ~0u, desc.Format, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, &sd, 0, 0, &bindings);
        for (UINT pass = 0; pass < ARRAYSIZE(views); ++pass)
        {
            const UINT expected = pass == 0 ? 0xff00ffff : pass == 9 ? 0xff000000 : 0xff00ff00;
            for (UINT i = 0; i < ARRAYSIZE(pixel_views); ++i)
                pixel_views[i] = views[pass == i + 1 ? 9 : i];
            bindings.view = views[pass == 9 ? 9 : 8];
            trace("Split SRV nine-view draw: pass %u, expected %#x\n", pass, expected);
            TestSample(device, context, views[0], ps, expected, 1, ~0u, desc.Format, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, &sd, 0, 0, &bindings);
        }
    }
    if (sampler) sampler->Release();
    for (auto view : views) if (view) view->Release();
}

static void TestVertexPixelSemanticLinkage(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs[] =
            "struct O { float4 p : SV_Position; float4 a : TEXCOORD0; float4 b : TEXCOORD1; };"
            "O main(uint id : SV_VertexID) { O o;"
            " o.p=float4(id==1 ? 3.0 : -1.0,id==2 ? -3.0 : 1.0,0,1);"
            " o.a=float4(0,0,1,0); o.b=float4(1,1,0,1); return o; }";
    static const char ps[] =
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : SV_Target { return a*.5 + b; }";
    const SampleVertexBindings bindings = {vs, NULL, NULL, NULL, NULL};
    trace("Link TEXCOORD0 and TEXCOORD1 when PS omits the VS position register\n");
    TestSample(device, context, NULL, ps, 0xff80ffff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1,
            DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
            NULL, 0, NULL, 0, NULL, NULL, 0, 0, &bindings);
}

START_TEST(vertex_texture_bindings)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
        char path[MAX_PATH];
        if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)))
            trace("PS4 UMD: %s\n", path);
        TestVertexTextureBindings(device, context);
        TestVertexPixelSemanticLinkage(device, context);
        if (!umd || (GetEnvironmentVariableA("LIBERNT_TEST_PS4_SEPARATE_VS_SRVS", path, sizeof(path)) == 1 &&
                     path[0] == '1'))
            TestSeparateVertexTextureBindings(device, context);
    });
}

static void TestBufferDimensions(ID3D11Device *device, ID3D11DeviceContext *context, bool from_hlsl)
{
    /* bufinfo r0.y, t127; mov o0.x, r0.y (raw, structured and typed declarations). */
    static const DWORD raw_ps[] =
    {
        0x43425844, 0x18cc8325, 0x5ed849c2, 0xa13cdda1, 0x2ba3160a, 0x00000001, 0x000000d0, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000001, 0x00000000,
        0x00000101, 0x545f5653, 0x65677261, 0xabab0074, 0x58454853, 0x00000058, 0x00000050, 0x00000016,
        0x0100086a, 0x030000a1, 0x00107000, 0x0000007f, 0x03000065, 0x00102012, 0x00000000, 0x02000068,
        0x00000001, 0x05000079, 0x00100022, 0x00000000, 0x00107e46, 0x0000007f, 0x05000036, 0x00102012,
        0x00000000, 0x0010001a, 0x00000000, 0x0100003e,
    };
    static const DWORD structured_ps[] =
    {
        0x43425844, 0x914e6507, 0xba137511, 0xa9ec0b34, 0x80d64dd2, 0x00000001, 0x000000d4, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000001, 0x00000000,
        0x00000101, 0x545f5653, 0x65677261, 0xabab0074, 0x58454853, 0x0000005c, 0x00000050, 0x00000017,
        0x0100086a, 0x040000a2, 0x00107000, 0x0000007f, 0x00000014, 0x03000065, 0x00102012, 0x00000000,
        0x02000068, 0x00000001, 0x05000079, 0x00100022, 0x00000000, 0x00107e46, 0x0000007f, 0x05000036,
        0x00102012, 0x00000000, 0x0010001a, 0x00000000, 0x0100003e,
    };
    static const DWORD typed_ps[] =
    {
        0x43425844, 0x1b970f26, 0x128cbfad, 0x7086162c, 0x818b107c, 0x00000001, 0x000000d4, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000001, 0x00000000,
        0x00000101, 0x545f5653, 0x65677261, 0xabab0074, 0x58454853, 0x0000005c, 0x00000050, 0x00000017,
        0x0100086a, 0x04000858, 0x00107000, 0x0000007f, 0x00005555, 0x03000065, 0x00102012, 0x00000000,
        0x02000068, 0x00000001, 0x05000079, 0x00100022, 0x00000000, 0x00107e46, 0x0000007f, 0x05000036,
        0x00102012, 0x00000000, 0x0010001a, 0x00000000, 0x0100003e,
    };
    static const struct
    {
        const DWORD *code;
        SIZE_T size;
        UINT misc, stride;
        DXGI_FORMAT format;
        UINT bound;
        const char *source;
    } cases[] = {
        {raw_ps, sizeof(raw_ps), D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0, DXGI_FORMAT_R32_TYPELESS, 20,
         "ByteAddressBuffer b : register(t127); uint main() : SV_Target { uint n; b.GetDimensions(n); return n; }"},
        {structured_ps, sizeof(structured_ps), D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 20, DXGI_FORMAT_UNKNOWN, 5,
         "struct Element { float4 color; uint flags; }; StructuredBuffer<Element> b : register(t127);"
         "uint main() : SV_Target { uint n, stride; b.GetDimensions(n, stride); return n | (stride << 16); }"},
        {typed_ps, sizeof(typed_ps), 0, 0, DXGI_FORMAT_R32_FLOAT, 5,
         "Buffer<float> b : register(t127); uint main() : SV_Target { uint n; b.GetDimensions(n); return n; }"},
    };
    for (const auto &test : cases)
    {
        trace("Buffer dimensions: misc %#x, format %u\n", test.misc, test.format);
        D3D11_BUFFER_DESC desc = {200, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, test.misc, test.stride};
        ID3D11Buffer *buffer = NULL;
        HRESULT hr = device->CreateBuffer(&desc, NULL, &buffer);
        ok(hr == S_OK, "Create dimensions buffer (misc %#x): %#lx\n", test.misc, hr);
        if (!buffer) continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = test.format;
        if (test.misc == D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS)
        {
            srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            srv.BufferEx.FirstElement = 4;
            srv.BufferEx.NumElements = 5;
            srv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        }
        else
        {
            srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            srv.Buffer.FirstElement = 4;
            srv.Buffer.NumElements = 5;
        }
        ID3D11ShaderResourceView *view = NULL;
        hr = device->CreateShaderResourceView(buffer, &srv, &view);
        ok(hr == S_OK, "Create dimensions subview (misc %#x): %#lx\n", test.misc, hr);
        if (view)
        {
            const UINT stride_bits = from_hlsl ? test.stride << 16 : 0;
            for (UINT i = 0; i < 2; ++i)
            {
                TestSample(device, context, i ? NULL : view, test.source,
                        stride_bits | (i ? 0 : test.bound), 1, ~0u, DXGI_FORMAT_R32_UINT,
                        1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                        from_hlsl ? NULL : test.code, from_hlsl ? 0 : test.size, NULL, 0, NULL, NULL, 127);
            }
            view->Release();
        }
        buffer->Release();
    }
}

static void TestRgb32BufferSrv(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const struct
    {
        DXGI_FORMAT format;
        UINT data[12];
        const char *source;
    } cases[] = {
        {DXGI_FORMAT_R32G32B32_FLOAT, {0, 0, 0, 0xbf800000, 0x40000000, 0x40400000,
                0x40800000, 0xc0a00000, 0x40c00000, 7, 8, 9},
         "Buffer<float4> b; uint main() : SV_Target {"
         "return (all(b.Load(0) == float4(-1,2,3,1)) ? 1 : 0) |"
         "(all(b.Load(1) == float4(4,-5,6,1)) ? 2 : 0) | (all(b.Load(2) == 0) ? 4 : 0); }"},
        {DXGI_FORMAT_R32G32B32_UINT, {0, 0, 0, 0x80000001, 2, 3, 4, 0xf0000005, 6, 7, 8, 9},
         "Buffer<uint4> b; uint main() : SV_Target {"
         "return (all(b.Load(0) == uint4(0x80000001u,2,3,1)) ? 1 : 0) |"
         "(all(b.Load(1) == uint4(4,0xf0000005u,6,1)) ? 2 : 0) | (all(b.Load(2) == 0) ? 4 : 0); }"},
        {DXGI_FORMAT_R32G32B32_SINT, {0, 0, 0, ~0u, 2, 3, 4, 0xfffffffbu, 6, 7, 8, 9},
         "Buffer<int4> b; uint main() : SV_Target {"
         "return (all(b.Load(0) == int4(-1,2,3,1)) ? 1 : 0) |"
         "(all(b.Load(1) == int4(4,-5,6,1)) ? 2 : 0) | (all(b.Load(2) == 0) ? 4 : 0); }"},
    };
    for (const auto &test : cases)
    {
        trace("RGB32 typed buffer format %u\n", test.format);
        D3D11_BUFFER_DESC desc = {sizeof(test.data), D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
        D3D11_SUBRESOURCE_DATA initial = {test.data, 0, 0};
        ID3D11Buffer *buffer = NULL;
        HRESULT hr = device->CreateBuffer(&desc, &initial, &buffer);
        ok(hr == S_OK, "Create RGB32 buffer: %#lx\n", hr);
        if (!buffer) continue;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = test.format;
        srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        srv.Buffer.FirstElement = 1;
        srv.Buffer.NumElements = 2;
        ID3D11ShaderResourceView *view = NULL;
        hr = device->CreateShaderResourceView(buffer, &srv, &view);
        ok(hr == S_OK, "Create RGB32 buffer subview: %#lx\n", hr);
        if (view)
        {
            TestSample(device, context, view, test.source, 7, 1, ~0u, DXGI_FORMAT_R32_UINT);
            view->Release();
        }
        buffer->Release();
    }
}

START_TEST(rgb32_buffer_srv)
{
    RunFeatureLevel11Test(TestRgb32BufferSrv);
}

START_TEST(shader_half_conversion)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
        char path[MAX_PATH] = {};
        if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)) < ARRAYSIZE(path) && path[0])
            trace("Half conversion UMD: %s\n", path);
        static const UINT bits[] = {
            0x3f801800, 0xbf801800, 0x33c00000, 0x337fffff,
            0x47800000, 0xc7800000, 0xff800000, 0x80000000,
        };
        static const char ps[] =
            "cbuffer Input : register(b0) { uint4 first; uint4 second; };"
            "uint main() : SV_Target {"
            "uint4 a = f32tof16(asfloat(first)); uint4 b = f32tof16(asfloat(second));"
            "return (a.x == 0x3c00 ? 1 : 0) | (a.y == 0xbc00 ? 2 : 0) |"
            "(a.z == 1 ? 4 : 0) | (a.w == 0 ? 8 : 0) |"
            "(b.x == 0x7bff ? 16 : 0) | (b.y == 0xfbff ? 32 : 0) |"
            "(b.z == 0xfc00 ? 64 : 0) | (b.w == 0x8000 ? 128 : 0); }";
        D3D11_BUFFER_DESC desc = {sizeof(bits), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER};
        D3D11_SUBRESOURCE_DATA initial = {bits, 0, 0};
        ID3D11Buffer *buffer = NULL;
        HRESULT hr = device->CreateBuffer(&desc, &initial, &buffer);
        ok(hr == S_OK, "Create half conversion constants: %#lx\n", hr);
        if (!buffer) return;
        SampleVertexBindings bindings = {fullscreen_vs, buffer, NULL, NULL, NULL};
        TestSample(device, context, NULL, ps, 0xff, 1, ~0u, DXGI_FORMAT_R32_UINT, 1, 1,
                DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, NULL, NULL, 0, 0, &bindings);
        buffer->Release();
    });
}

START_TEST(shader_constant_buffer_bounds)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
        char path[MAX_PATH] = {};
        if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)) < ARRAYSIZE(path) && path[0])
            trace("Constant buffer bounds UMD: %s\n", path);
        static const UINT constants[] = {17, 18, 19, 20, 41, 42, 43, 44};
        static const UINT indices[] = {1, 2, 0x10000000, 0x10000001};
        static const char ps[] =
            "cbuffer Data : register(b0) { uint4 values[2]; };"
            "cbuffer Index : register(b13) { uint4 index; };"
            "uint main() : SV_Target {"
            "return (values[index.x].z == 43 ? 1 : 0) | (values[index.y].w == 0 ? 2 : 0) |"
            "(values[index.z].x == 0 ? 4 : 0) | (values[index.w].y == 0 ? 8 : 0); }";
        const void *data[] = {constants, indices};
        const UINT sizes[] = {sizeof(constants), sizeof(indices)};
        ID3D11Buffer *buffers[2] = {};
        for (UINT i = 0; i < ARRAYSIZE(buffers); ++i)
        {
            D3D11_BUFFER_DESC desc = {sizes[i], D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER};
            D3D11_SUBRESOURCE_DATA initial = {data[i], 0, 0};
            HRESULT hr = device->CreateBuffer(&desc, &initial, &buffers[i]);
            ok(hr == S_OK, "Create constant buffer %u for bounds test: %#lx\n", i, hr);
        }
        if (buffers[0] && buffers[1])
        {
            SampleVertexBindings bindings = {fullscreen_vs, buffers[0], buffers[1], NULL, NULL};
            TestSample(device, context, NULL, ps, 0xf, 1, ~0u, DXGI_FORMAT_R32_UINT, 1, 1,
                    DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                    NULL, 0, NULL, 0, NULL, NULL, 0, 0, &bindings);
        }
        for (ID3D11Buffer *buffer : buffers)
            if (buffer) buffer->Release();
    });
}

static void TestUavBufferResult(ID3D11Device *device, ID3D11DeviceContext *context,
        const char *source, DXGI_FORMAT format, UINT expected_count)
{
    /* bufinfo r0.xyzw, u0; store_raw u0.xyzw, l(0), r0.xyzw */
    static const DWORD code[] =
    {
        0x43425844, 0xaade168a, 0xadeb013d, 0x10eeb8d0, 0x4a5fb3f3, 0x00000001, 0x000000b8, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x00000064, 0x00050050, 0x00000019, 0x0100086a,
        0x0300009d, 0x0011e000, 0x00000000, 0x02000068, 0x00000001, 0x0400009b, 0x00000001, 0x00000001,
        0x00000001, 0x05000079, 0x001000f2, 0x00000000, 0x0011ee46, 0x00000000, 0x070000a6, 0x0011e0f2,
        0x00000000, 0x00004001, 0x00000000, 0x00100e46, 0x00000000, 0x0100003e,
    };
    const UINT poison[] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u};
    const D3D11_SUBRESOURCE_DATA data = {poison, 0, 0};
    const bool raw = format == DXGI_FORMAT_R32_TYPELESS;
    const bool structured = format == DXGI_FORMAT_UNKNOWN;
    D3D11_BUFFER_DESC desc = {sizeof(poison), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0,
                            raw ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS :
                                  structured ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0u,
                            structured ? static_cast<UINT>(sizeof(UINT)) : 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    D3D11_MAPPED_SUBRESOURCE map = {};
    ID3D11ComputeShader *shader = NULL;
    ID3D11Buffer *buffer = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    HRESULT hr;
    if (source)
    {
        HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
                GetProcAddress(compiler, "D3DCompile")) : NULL;
        ID3DBlob *bytecode = NULL, *errors = NULL;
        if (!compile)
        {
            skip("Shader compiler unavailable\n");
            if (compiler) FreeLibrary(compiler);
            return;
        }
        hr = compile(source, strlen(source), NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &bytecode, &errors);
        ok(hr == S_OK && bytecode, "Compile buffer dimensions CS: %#lx %s\n",
                hr, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (errors) errors->Release();
        if (FAILED(hr) || !bytecode) { FreeLibrary(compiler); return; }
        hr = device->CreateComputeShader(bytecode->GetBufferPointer(), bytecode->GetBufferSize(), NULL, &shader);
        bytecode->Release();
        FreeLibrary(compiler);
    }
    else
        hr = device->CreateComputeShader(code, sizeof(code), NULL, &shader);
    ok(hr == S_OK, "Create bufinfo compute shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateBuffer(&desc, &data, &buffer);
    ok(hr == S_OK, "Create raw buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.Format = format;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.FirstElement = 1;
    view.Buffer.NumElements = 4;
    view.Buffer.Flags = raw ? D3D11_BUFFER_UAV_FLAG_RAW : 0u;
    hr = device->CreateUnorderedAccessView(buffer, &view, &uav);
    ok(hr == S_OK, "Create raw UAV subview: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateBuffer(&desc, NULL, &staging);
    ok(hr == S_OK, "Create raw buffer readback: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    context->CSSetShader(shader, NULL, 0);
    context->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
    context->Dispatch(1, 1, 1);
    context->ClearState();
    context->CopyResource(staging, buffer);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map bufinfo result: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const UINT *values = static_cast<const UINT *>(map.pData);
        for (UINT i = 0; i < ARRAYSIZE(poison); ++i)
        {
            UINT expected = (i >= 1 && i <= 4) ? expected_count : poison[i];
            ok(values[i] == expected, "bufinfo UAV word %u: %#x, expected %#x\n", i, values[i], expected);
        }
        context->Unmap(staging, 0);
    }

cleanup:
    if (staging) staging->Release();
    if (uav) uav->Release();
    if (buffer) buffer->Release();
    if (shader) shader->Release();
}

START_TEST(buffer_dimensions)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestBufferDimensions(device, context, false);
        TestUavBufferResult(device, context, NULL, DXGI_FORMAT_R32_TYPELESS, 16);
    });
}

START_TEST(buffer_dimensions_hlsl)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestBufferDimensions(device, context, true);
        TestUavBufferResult(device, context,
                "RWByteAddressBuffer b : register(u0); [numthreads(1,1,1)] void main() {"
                "uint n; b.GetDimensions(n); b.Store4(0, uint4(n,n,n,n)); }", DXGI_FORMAT_R32_TYPELESS, 16);
        TestUavBufferResult(device, context,
                "RWBuffer<uint> b : register(u0); [numthreads(1,1,1)] void main() {"
                "uint n; b.GetDimensions(n); b[0]=n; b[1]=n; b[2]=n; b[3]=n; }", DXGI_FORMAT_R32_UINT, 4);
        TestUavBufferResult(device, context,
                "RWStructuredBuffer<uint> b : register(u0); [numthreads(1,1,1)] void main() {"
                "uint n,s; b.GetDimensions(n,s); uint v=n|(s<<16); b[0]=v; b[1]=v; b[2]=v; b[3]=v; }",
                DXGI_FORMAT_UNKNOWN, 4 | (4 << 16));
    });
}

START_TEST(uav_memory_barrier)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        HMODULE umd = GetModuleHandleA("ps4d3d11.dll");
        char path[MAX_PATH] = {};
        if (umd && GetModuleFileNameA(umd, path, ARRAYSIZE(path)) < ARRAYSIZE(path) && path[0])
            trace("UAV barrier UMD: %s\n", path);
        TestUavBufferResult(device, context,
                "RWBuffer<uint> b : register(u0);"
                "[numthreads(128,1,1)] void main(uint i : SV_GroupIndex) {"
                "if (i == 0) b[0] = 0x12345678;"
                "DeviceMemoryBarrierWithGroupSync();"
                "if (i == 64) { uint v = b[0]; b[0] = v; b[1] = v; b[2] = v; b[3] = v; } }",
                DXGI_FORMAT_R32_UINT, 0x12345678);
    });
}

static void TestShaderSwitch(ID3D11Device *device, ID3D11DeviceContext *context)
{
    /* 4x2 threads: switch (x) { default: v=9; break;
     * case 1: switch (y) { case 0: v=11; break; case 1: v=12; break; } break;
     * case 2: v=22; break; } u0.Store(4 * (x + 4*y), v);
     * Use explicit DXBC to keep DEFAULT before CASE regardless of frontend.
     */
    static const DWORD code[] =
    {
        0x43425844, 0x82d2f179, 0x12d87890, 0x5f8e9108, 0x0f958c54, 0x00000001, 0x00000194, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x00000140, 0x00050050, 0x00000050, 0x0100006a,
        0x0300009d, 0x0011e000, 0x00000000, 0x0200005f, 0x00022032, 0x02000068, 0x00000002, 0x0400009b,
        0x00000004, 0x00000002, 0x00000001, 0x07000023, 0x00100012, 0x00000000, 0x0002201a, 0x00004001,
        0x00000004, 0x0002200a, 0x07000029, 0x00100012, 0x00000000, 0x0010000a, 0x00000000, 0x00004001,
        0x00000002, 0x0200004c, 0x0002200a, 0x0100000a, 0x05000036, 0x00100012, 0x00000001, 0x00004001,
        0x00000009, 0x01000002, 0x03000006, 0x00004001, 0x00000001, 0x0200004c, 0x0002201a, 0x03000006,
        0x00004001, 0x00000000, 0x05000036, 0x00100012, 0x00000001, 0x00004001, 0x0000000b, 0x01000002,
        0x03000006, 0x00004001, 0x00000001, 0x05000036, 0x00100012, 0x00000001, 0x00004001, 0x0000000c,
        0x01000002, 0x01000017, 0x01000002, 0x03000006, 0x00004001, 0x00000002, 0x05000036, 0x00100012,
        0x00000001, 0x00004001, 0x00000016, 0x01000002, 0x01000017, 0x070000a6, 0x0011e012, 0x00000000,
        0x0010000a, 0x00000000, 0x0010000a, 0x00000001, 0x0100003e,
    };
    const UINT expected[] = {9, 11, 22, 9, 9, 12, 22, 9};
    const UINT initial[ARRAYSIZE(expected)] = {};
    const D3D11_SUBRESOURCE_DATA data = {initial, 0, 0};
    D3D11_BUFFER_DESC desc = {sizeof(expected), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
        0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    D3D11_MAPPED_SUBRESOURCE map = {};
    ID3D11ComputeShader *shader = NULL;
    ID3D11Buffer *buffer = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;

    HRESULT hr = device->CreateComputeShader(code, sizeof(code), NULL, &shader);
    ok(hr == S_OK, "Create switch compute shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateBuffer(&desc, &data, &buffer);
    ok(hr == S_OK, "Create switch output buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = ARRAYSIZE(expected);
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    hr = device->CreateUnorderedAccessView(buffer, &view, &uav);
    ok(hr == S_OK, "Create switch output UAV: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateBuffer(&desc, NULL, &staging);
    ok(hr == S_OK, "Create switch readback buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    context->CSSetShader(shader, NULL, 0);
    context->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
    context->Dispatch(1, 1, 1);
    context->ClearState();
    context->CopyResource(staging, buffer);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map switch readback: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const UINT *values = static_cast<const UINT *>(map.pData);
        for (UINT i = 0; i < ARRAYSIZE(expected); ++i)
            ok(values[i] == expected[i], "Switch lane %u: %u, expected %u\n", i, values[i], expected[i]);
        context->Unmap(staging, 0);
    }

cleanup:
    if (staging) staging->Release();
    if (uav) uav->Release();
    if (buffer) buffer->Release();
    if (shader) shader->Release();
}

START_TEST(shader_switch)
{
    RunFeatureLevel11Test(TestShaderSwitch);
}

START_TEST(compute_binding_slots)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestShaderBindingSlots(device, context, true);
    });
}

START_TEST(shader_lod_compile)
{
    static const char texture2d[] =
            "Texture2D t; SamplerState s;"
            "float2 main(float2 uv : TEXCOORD0) : SV_Target {"
            "return float2(t.CalculateLevelOfDetail(s, uv), t.CalculateLevelOfDetailUnclamped(s, uv)); }";
    static const char cube_array[] =
            "TextureCubeArray<uint4> t; SamplerState s;"
            "float main(float3 dir : TEXCOORD0) : SV_Target { return t.CalculateLevelOfDetailUnclamped(s, dir); }";
    static const char multisample[] =
            "Texture2DMS<float4> t; SamplerState s;"
            "float main(float2 uv : TEXCOORD0) : SV_Target { return t.CalculateLevelOfDetail(s, uv); }";
    static const char comparison[] =
            "Texture2D t; SamplerComparisonState s;"
            "float main(float2 uv : TEXCOORD0) : SV_Target { return t.CalculateLevelOfDetail(s, uv); }";
    static const struct { const char *Source, *Profile; bool Valid; } cases[] = {
        {texture2d, "ps_4_1", true},
        {cube_array, "ps_5_0", true},
        {texture2d, "ps_4_0", false},
        {texture2d, "vs_5_0", false},
        {multisample, "ps_5_0", false},
        {comparison, "ps_5_0", false},
    };
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    auto disassemble = compiler ? reinterpret_cast<decltype(&D3DDisassemble)>(
            GetProcAddress(compiler, "D3DDisassemble")) : NULL;

    if (!compile || !disassemble)
    {
        skip("Shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }

    for (UINT i = 0; i < ARRAYSIZE(cases); ++i)
    {
        const auto &test = cases[i];
        ID3DBlob *code = NULL, *errors = NULL, *text = NULL;
        HRESULT hr = compile(test.Source, strlen(test.Source), NULL, NULL, NULL,
                "main", test.Profile, 0, 0, &code, &errors);
        ok(test.Valid ? SUCCEEDED(hr) && code : FAILED(hr) && !code, "LOD case %u (%s): %#lx %s\n",
                i, test.Profile, hr, errors ? static_cast<const char *>(errors->GetBufferPointer()) : "");
        if (test.Valid && code)
        {
            hr = disassemble(code->GetBufferPointer(), code->GetBufferSize(), 0, NULL, &text);
            ok(SUCCEEDED(hr) && text && strstr(static_cast<const char *>(text->GetBufferPointer()), "\nlod "),
                    "LOD case %u did not emit a lod instruction: %#lx\n", i, hr);
        }
        if (text) text->Release();
        if (code) code->Release();
        if (errors) errors->Release();
    }
    FreeLibrary(compiler);
}

static void TestMrt(ID3D11Device *device, ID3D11DeviceContext *context)
{
    static const char vs_source[] =
            "float4 main(uint id : SV_VertexID) : SV_Position {"
            "return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0, 1);}";
    static const char ps_source[] =
            "struct O { float4 a : SV_Target0; float4 b : SV_Target1;"
            "float4 c : SV_Target2; float4 d : SV_Target3; float4 e : SV_Target4;"
            "float4 f : SV_Target5; float4 g : SV_Target6; float4 h : SV_Target7; };"
            "O main() { O o; o.a=float4(1,0,0,1); o.b=float4(0,1,0,1);"
            "o.c=float4(0,0,1,1); o.d=float4(1,1,0,1); o.e=float4(1,0,1,1);"
            "o.f=float4(1,1,1,1); o.g=float4(0,0,0,1); o.h=float4(0,1,1,1); return o; }";
    const UINT expected[8] = {0xff0000ff, 0xff00ff00, 0xffff0000, 0xff00ffff,
                             0xffff00ff, 0xffffffff, 0xff000000, 0xffffff00};
    const FLOAT blue[4] = {0, 0, 1, 0};
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
            GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3DBlob *vs_code = NULL, *ps_code = NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Texture2D *textures[8] = {}, *staging = NULL;
    ID3D11RenderTargetView *rtvs[8] = {};
    ID3D11BlendState *blend = NULL;
    D3D11_TEXTURE2D_DESC desc = {};
    D3D11_BLEND_DESC blend_desc = {};
    const D3D11_VIEWPORT viewport = {0, 0, 129, 5, 0, 1};
    HRESULT hr;

    if (!compile)
    {
        skip("Shader compiler unavailable\n");
        goto cleanup;
    }
    hr = compile(vs_source, sizeof(vs_source) - 1, NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &vs_code, NULL);
    ok(hr == S_OK, "Compile MRT vertex shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = compile(ps_source, sizeof(ps_source) - 1, NULL, NULL, NULL, "main", "ps_4_0", 0, 0, &ps_code, NULL);
    ok(hr == S_OK, "Compile MRT pixel shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), NULL, &vs);
    ok(hr == S_OK, "Create MRT vertex shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), NULL, &ps);
    ok(hr == S_OK, "Create MRT pixel shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    desc.Width = 129;
    desc.Height = 5;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    for (UINT i = 0; i < ARRAYSIZE(rtvs); ++i)
    {
        hr = device->CreateTexture2D(&desc, NULL, &textures[i]);
        ok(hr == S_OK, "Create texture %u: %#lx\n", i, hr);
        if (FAILED(hr)) goto cleanup;
        hr = device->CreateRenderTargetView(textures[i], NULL, &rtvs[i]);
        ok(hr == S_OK, "Create RTV %u: %#lx\n", i, hr);
        if (FAILED(hr)) goto cleanup;
    }
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create MRT readback texture: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    blend_desc.IndependentBlendEnable = TRUE;
    for (auto &target : blend_desc.RenderTarget)
        target = {FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
                  D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 0};
    blend_desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
    blend_desc.RenderTarget[7] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_SUBTRACT,
            D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD,
            D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE};
    hr = device->CreateBlendState(&blend_desc, &blend);
    ok(hr == S_OK, "Create independent blend state: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    context->RSSetViewports(1, &viewport);
    context->VSSetShader(vs, NULL, 0);
    context->PSSetShader(ps, NULL, 0);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (UINT pass = 0; pass < 3; ++pass)
    {
        ID3D11RenderTargetView *bound[8] = {};
        for (UINT i = 0; i < ARRAYSIZE(rtvs); ++i)
        {
            context->ClearRenderTargetView(rtvs[i], blue);
            if (!pass || i == 7 || (pass == 2 && i == 0)) bound[i] = rtvs[i];
        }
        context->OMSetRenderTargets(ARRAYSIZE(bound), bound, NULL);
        context->OMSetBlendState(pass == 2 ? blend : NULL, NULL, ~0u);
        context->Draw(3, 0);
        context->OMSetRenderTargets(0, NULL, NULL);
        for (UINT i = 0; i < ARRAYSIZE(rtvs); ++i)
        {
            D3D11_MAPPED_SUBRESOURCE map = {};
            UINT pixel, want = bound[i] ? expected[i] : 0x00ff0000;
            if (pass == 2 && bound[i]) want = i == 0 ? 0x00ff00ff : 0x0000ff00;
            context->CopyResource(staging, textures[i]);
            hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
            ok(hr == S_OK, "Map pass %u RTV %u: %#lx\n", pass, i, hr);
            if (FAILED(hr)) continue;
            memcpy(&pixel, static_cast<const BYTE *>(map.pData) + map.RowPitch * 2 + 64 * sizeof(pixel), sizeof(pixel));
            ok(pixel == want, "Pass %u RTV %u pixel %#08x, expected %#08x\n", pass, i, pixel, want);
            context->Unmap(staging, 0);
        }
    }
    ok(device->GetDeviceRemovedReason() == S_OK, "Device removed during MRT drawing\n");

cleanup:
    context->ClearState();
    if (blend) blend->Release();
    if (staging) staging->Release();
    for (UINT i = 0; i < ARRAYSIZE(rtvs); ++i)
    {
        if (rtvs[i]) rtvs[i]->Release();
        if (textures[i]) textures[i]->Release();
    }
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (ps_code) ps_code->Release();
    if (vs_code) vs_code->Release();
    if (compiler) FreeLibrary(compiler);
}

START_TEST(render_targets)
{
    RunFeatureLevel11Test(TestMrt);
}

static const UINT uav_shader_count = 4;

static bool CreateUavCounterShaders(ID3D11Device *device, ID3D11ComputeShader *(&shaders)[uav_shader_count])
{
    /* Use SM5 bytecode so this driver test does not depend on HLSL support for counter views. */
    static const DWORD append_cs[] =
    {
        /* u7.Append(10 + dispatch_id.x) */
        0x43425844, 0x189fbfb8, 0x62691735, 0xcd30093e, 0x3ed49fc1, 0x00000001, 0x000000e4, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x00000090, 0x00050050, 0x00000024, 0x0100086a,
        0x0400009e, 0x0011e000, 0x00000007, 0x00000004, 0x0200005f, 0x00020012, 0x02000068, 0x00000001,
        0x0400009b, 0x00000001, 0x00000001, 0x00000001, 0x050000b2, 0x00100012, 0x00000000, 0x0011e000,
        0x00000007, 0x0600001e, 0x00100022, 0x00000000, 0x0002000a, 0x00004001, 0x0000000a, 0x090000a8,
        0x0011e012, 0x00000007, 0x0010000a, 0x00000000, 0x00004001, 0x00000000, 0x0010001a, 0x00000000,
        0x0100003e,
    };
    static const DWORD consume_cs[] =
    {
        /* u0.Store(16 + dispatch_id.x * 4, u7.Consume()) */
        0x43425844, 0x24b33534, 0x5115b2c8, 0x75334126, 0xe66bfe4b, 0x00000001, 0x00000130, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x000000dc, 0x00050050, 0x00000037, 0x0100086a,
        0x0300009d, 0x0011e000, 0x00000000, 0x0400009e, 0x0011e000, 0x00000007, 0x00000004, 0x0200005f,
        0x00020012, 0x02000068, 0x00000001, 0x0400009b, 0x00000001, 0x00000001, 0x00000001, 0x050000b3,
        0x00100012, 0x00000000, 0x0011e000, 0x00000007, 0x8b0000a7, 0x80002302, 0x00199983, 0x00100022,
        0x00000000, 0x0010000a, 0x00000000, 0x00004001, 0x00000000, 0x0011e006, 0x00000007, 0x06000029,
        0x00100012, 0x00000000, 0x0002000a, 0x00004001, 0x00000002, 0x0700001e, 0x00100012, 0x00000000,
        0x0010000a, 0x00000000, 0x00004001, 0x00000010, 0x070000a6, 0x0011e012, 0x00000000, 0x0010000a,
        0x00000000, 0x0010001a, 0x00000000, 0x0100003e,
    };
    static const DWORD increment_cs[] =
    {
        /* u0.Store(28, u7.IncrementCounter()) */
        0x43425844, 0x88ff4a44, 0xd30310a3, 0x330aa25f, 0xd339d861, 0x00000001, 0x000000c8, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x00000074, 0x00050050, 0x0000001d, 0x0100086a,
        0x0300009d, 0x0011e000, 0x00000000, 0x0480009e, 0x0011e000, 0x00000007, 0x00000004, 0x02000068,
        0x00000001, 0x0400009b, 0x00000001, 0x00000001, 0x00000001, 0x050000b2, 0x00100012, 0x00000000,
        0x0011e000, 0x00000007, 0x070000a6, 0x0011e012, 0x00000000, 0x00004001, 0x0000001c, 0x0010000a,
        0x00000000, 0x0100003e,
    };
    static const DWORD decrement_cs[] =
    {
        /* u0.Store(32, u7.DecrementCounter()) */
        0x43425844, 0x0244ddfc, 0x12d409a2, 0xe7adf672, 0x0d0082e1, 0x00000001, 0x000000c8, 0x00000003,
        0x0000002c, 0x0000003c, 0x0000004c, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x00000008, 0x00000000, 0x00000008, 0x58454853, 0x00000074, 0x00050050, 0x0000001d, 0x0100086a,
        0x0300009d, 0x0011e000, 0x00000000, 0x0480009e, 0x0011e000, 0x00000007, 0x00000004, 0x02000068,
        0x00000001, 0x0400009b, 0x00000001, 0x00000001, 0x00000001, 0x050000b3, 0x00100012, 0x00000000,
        0x0011e000, 0x00000007, 0x070000a6, 0x0011e012, 0x00000000, 0x00004001, 0x00000020, 0x0010000a,
        0x00000000, 0x0100003e,
    };
    static const struct { const DWORD *code; SIZE_T size; } fixtures[uav_shader_count] =
    {
        {append_cs, sizeof(append_cs)}, {consume_cs, sizeof(consume_cs)},
        {increment_cs, sizeof(increment_cs)}, {decrement_cs, sizeof(decrement_cs)}
    };
    bool pass = true;
    for (UINT i = 0; i < uav_shader_count; ++i)
    {
        HRESULT hr = device->CreateComputeShader(fixtures[i].code, fixtures[i].size, NULL, &shaders[i]);
        ok(hr == S_OK, "Create UAV counter shader %u: %#lx\n", i, hr);
        pass &= SUCCEEDED(hr);
    }
    return pass;
}

static void RunUavCounterTest(ID3D11Device *device, ID3D11DeviceContext *context, bool dispatch)
{
    const UINT guard = 0x12345678, zero = 0, three = 3, five = 5, six = 6, keep = ~0u;
    const UINT expected[] = {guard, 3, 6, dispatch ? 0u : 3u, guard, guard, guard,
                             dispatch ? 5u : guard, dispatch ? 5u : guard, dispatch ? 5u : 6u, 0, guard};
    UINT initial[ARRAYSIZE(expected)];
    ID3D11ComputeShader *shaders[uav_shader_count] = {};
    ID3D11Buffer *data = NULL, *result = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *append = NULL, *counter = NULL, *output = NULL;
    D3D11_BUFFER_DESC desc = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    D3D11_MAPPED_SUBRESOURCE map = {};
    D3D11_SUBRESOURCE_DATA init = {initial, 0, 0};
    HRESULT hr;

    if (dispatch && !CreateUavCounterShaders(device, shaders))
        goto cleanup;

    desc.ByteWidth = 12 * sizeof(UINT);
    desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(UINT);
    hr = device->CreateBuffer(&desc, NULL, &data);
    ok(hr == S_OK, "Create structured buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.FirstElement = 2;
    view.Buffer.NumElements = 8;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_APPEND;
    hr = device->CreateUnorderedAccessView(data, &view, &append);
    ok(hr == S_OK, "Create append view: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_COUNTER;
    hr = device->CreateUnorderedAccessView(data, &view, &counter);
    ok(hr == S_OK, "Create independent counter view of same data: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    for (auto &word : initial) word = guard;
    desc.ByteWidth = sizeof(initial);
    desc.BindFlags = dispatch ? D3D11_BIND_UNORDERED_ACCESS : 0;
    desc.MiscFlags = dispatch ? D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS : 0;
    desc.StructureByteStride = 0;
    hr = device->CreateBuffer(&desc, &init, &result);
    ok(hr == S_OK, "Create result buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    if (dispatch)
    {
        view.Format = DXGI_FORMAT_R32_TYPELESS;
        view.Buffer.FirstElement = 0;
        view.Buffer.NumElements = ARRAYSIZE(initial);
        view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        hr = device->CreateUnorderedAccessView(result, &view, &output);
        ok(hr == S_OK, "Create result raw UAV: %#lx\n", hr);
        if (FAILED(hr)) goto cleanup;
        context->CSSetUnorderedAccessViews(0, 1, &output, NULL);
    }
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateBuffer(&desc, NULL, &staging);
    ok(hr == S_OK, "Create counter readback buffer: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    context->CopyStructureCount(result, 40, append);
    context->CSSetUnorderedAccessViews(7, 1, &append, dispatch ? &zero : &three);
    if (dispatch)
    {
        context->CSSetShader(shaders[0], NULL, 0);
        context->Dispatch(3, 1, 1);
    }
    context->CopyStructureCount(result, 4, append);

    context->CSSetUnorderedAccessViews(7, 1, &counter, dispatch ? &five : &six);
    if (dispatch)
    {
        context->CSSetShader(shaders[2], NULL, 0);
        context->Dispatch(1, 1, 1);
    }
    context->CopyStructureCount(result, 8, counter);

    context->CSSetUnorderedAccessViews(7, 1, &append, &keep);
    if (dispatch)
    {
        context->CSSetShader(shaders[1], NULL, 0);
        context->Dispatch(3, 1, 1);
    }
    context->CopyStructureCount(result, 12, append);

    context->CSSetUnorderedAccessViews(7, 1, &counter, NULL);
    if (dispatch)
    {
        context->CSSetShader(shaders[3], NULL, 0);
        context->Dispatch(1, 1, 1);
    }
    context->CopyStructureCount(result, 36, counter);
    context->ClearState();
    append->Release(); append = NULL;
    counter->Release(); counter = NULL;

    context->CopyResource(staging, result);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    ok(hr == S_OK, "Map UAV counter results: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const UINT *words = static_cast<const UINT *>(map.pData);
        UINT consumed = 0;
        for (UINT i = 0; i < ARRAYSIZE(expected); ++i)
        {
            if (!dispatch || i < 4 || i > 6)
                ok(words[i] == expected[i], "DWORD %u: got %#x expected %#x\n", i, words[i], expected[i]);
            else if (words[i] >= 10 && words[i] <= 12)
                consumed |= 1u << (words[i] - 10);
        }
        if (dispatch)
            ok(consumed == 7, "Consume returned %u, %u, %u; expected the set {10, 11, 12}\n",
                    words[4], words[5], words[6]);
        context->Unmap(staging, 0);
    }
    ok(device->GetDeviceRemovedReason() == S_OK, "Device removed during UAV counter operations\n");

cleanup:
    context->ClearState();
    if (staging) staging->Release();
    if (output) output->Release();
    if (result) result->Release();
    if (counter) counter->Release();
    if (append) append->Release();
    if (data) data->Release();
    for (auto shader : shaders)
        if (shader) shader->Release();
}

static void TestUavCounterShaders(ID3D11Device *device, ID3D11DeviceContext *)
{
    ID3D11ComputeShader *shaders[uav_shader_count] = {};
    CreateUavCounterShaders(device, shaders);
    for (auto shader : shaders)
        if (shader) shader->Release();
}

static void TestUavCounterCopy(ID3D11Device *device, ID3D11DeviceContext *context)
{
    RunUavCounterTest(device, context, false);
}

static void TestUavCounters(ID3D11Device *device, ID3D11DeviceContext *context)
{
    RunUavCounterTest(device, context, true);
}

START_TEST(uav_counter_copy)
{
    RunFeatureLevel11Test(TestUavCounterCopy);
}

static void TestPixelRawUav(ID3D11Device *device, ID3D11DeviceContext *context)
{
    // The in-box compiler cannot compile RWByteAddressBuffer.InterlockedAdd.
    // store_raw u1, 0, 42; imm_atomic_iadd r0.x, u1, 4, 7; store_raw u1, 8, r0.x;
    // mov o0, float4(1,0,0,1); ret.
    static const DWORD ps_code[] =
    {
        0x43425844, 0x12e4b04f, 0x858cb9ea, 0x77bd67ba, 0x65065b37, 0x00000001, 0x00000120, 0x00000003,
        0x0000002c, 0x0000003c, 0x00000070, 0x4e475349, 0x00000008, 0x00000000, 0x00000008, 0x4e47534f,
        0x0000002c, 0x00000001, 0x00000008, 0x00000020, 0x00000000, 0x00000000, 0x00000003, 0x00000000,
        0x0000000f, 0x545f5653, 0x65677261, 0x00000074, 0x58454853, 0x000000a8, 0x00000050, 0x0000002a,
        0x0300009d, 0x0011e000, 0x00000001, 0x03000065, 0x001020f2, 0x00000000, 0x02000068, 0x00000001,
        0x070000a6, 0x0011e012, 0x00000001, 0x00004001, 0x00000000, 0x00004001, 0x0000002a, 0x090000b4,
        0x00100012, 0x00000000, 0x0011e012, 0x00000001, 0x00004001, 0x00000004, 0x00004001, 0x00000007,
        0x070000a6, 0x0011e012, 0x00000001, 0x00004001, 0x00000008, 0x00100006, 0x00000000, 0x08000036,
        0x001020f2, 0x00000000, 0x00004002, 0x3f800000, 0x00000000, 0x00000000, 0x3f800000, 0x0100003e,
    };
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
        GetProcAddress(compiler, "D3DCompile")) : NULL;
    ID3DBlob *vs_code = NULL;
    ID3D11VertexShader *vs = NULL;
    ID3D11PixelShader *ps = NULL;
    ID3D11Buffer *result = NULL, *staging = NULL;
    ID3D11Texture2D *target = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    const UINT initial[] = {0xdeadbeef, 3, 0xdeadbeef, 0xaabbccdd};
    const UINT expected[] = {42, 10, 3, 0xaabbccdd};
    D3D11_SUBRESOURCE_DATA data = {initial, 0, 0};
    D3D11_BUFFER_DESC buffer = {sizeof(initial), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
                              0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    D3D11_TEXTURE2D_DESC tex = {};
    D3D11_MAPPED_SUBRESOURCE map = {};
    const D3D11_VIEWPORT viewport = {0, 0, 1, 1, 0, 1};
    HRESULT hr;
    const char *step = "compile VS";

    if (!compile)
    {
        skip("Shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }
    hr = compile(fullscreen_vs, sizeof(fullscreen_vs) - 1, NULL, NULL, NULL, "main", "vs_4_0", 0, 0, &vs_code, NULL);
    if (SUCCEEDED(hr)) { step = "create VS"; hr = device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), NULL, &vs); }
    if (SUCCEEDED(hr)) { step = "create PS"; hr = device->CreatePixelShader(ps_code, sizeof(ps_code), NULL, &ps); }
    if (SUCCEEDED(hr)) { step = "create result buffer"; hr = device->CreateBuffer(&buffer, &data, &result); }
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = 3;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    if (SUCCEEDED(hr)) { step = "create UAV"; hr = device->CreateUnorderedAccessView(result, &view, &uav); }
    buffer.Usage = D3D11_USAGE_STAGING;
    buffer.BindFlags = buffer.MiscFlags = 0;
    buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(hr)) { step = "create staging buffer"; hr = device->CreateBuffer(&buffer, NULL, &staging); }
    tex.Width = tex.Height = tex.ArraySize = tex.MipLevels = tex.SampleDesc.Count = 1;
    tex.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (SUCCEEDED(hr)) { step = "create target texture"; hr = device->CreateTexture2D(&tex, NULL, &target); }
    if (SUCCEEDED(hr)) { step = "create RTV"; hr = device->CreateRenderTargetView(target, NULL, &rtv); }
    ok(hr == S_OK, "Set up PS raw UAV draw (%s): %#lx\n", step, hr);
    if (SUCCEEDED(hr))
    {
        context->VSSetShader(vs, NULL, 0);
        context->PSSetShader(ps, NULL, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->RSSetViewports(1, &viewport);
        context->OMSetRenderTargetsAndUnorderedAccessViews(1, &rtv, NULL, 1, 1, &uav, NULL);
        context->Draw(3, 0);
        context->ClearState();
        context->CopyResource(staging, result);
        hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
        ok(hr == S_OK, "Map PS UAV results: %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            const UINT *value = static_cast<const UINT *>(map.pData);
            for (UINT i = 0; i < ARRAYSIZE(expected); ++i)
                ok(value[i] == expected[i], "PS UAV DWORD %u: got %#x expected %#x\n", i, value[i], expected[i]);
            context->Unmap(staging, 0);
        }
    }
    if (rtv) rtv->Release();
    if (target) target->Release();
    if (uav) uav->Release();
    if (staging) staging->Release();
    if (result) result->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (vs_code) vs_code->Release();
    FreeLibrary(compiler);
}

START_TEST(pixel_raw_uav)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        char enabled[2];
        if (GetModuleHandleA("ps4d3d11.dll") &&
            (GetEnvironmentVariableA("LIBERNT_TEST_PS4_PIXEL_RAW_UAV", enabled, sizeof(enabled)) != 1 || enabled[0] != '1'))
        {
            skip("PS4 raw pixel UAV opt-in unavailable\n");
            return;
        }
        TestPixelRawUav(device, context);
    });
}

START_TEST(uav_counter_shaders)
{
    RunFeatureLevel11Test(TestUavCounterShaders);
}

START_TEST(uav_counters)
{
    RunFeatureLevel11Test(TestUavCounters);
}

START_TEST(texture_dimensions)
{
    typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE,
            UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HMODULE runtime = LoadLibraryW(L"d3d11.dll");
    CREATE_DEVICE create = runtime ? reinterpret_cast<CREATE_DEVICE>(GetProcAddress(runtime, "D3D11CreateDevice")) : NULL;
    if (!create) { skip("D3D11 unavailable\n"); return; }
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    D3D_FEATURE_LEVEL level;
    HRESULT hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) { skip("Hardware D3D11 unavailable: %#lx\n", hr); FreeLibrary(runtime); return; }
    trace("Hardware D3D11 feature level %#x\n", level);
    TestVolumeMipView(device, context);
    const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
    for (UINT i = 0; i < ARRAYSIZE(formats); ++i)
    {
        UINT support = 0;
        hr = device->CheckFormatSupport(formats[i], &support);
        ok(hr == S_OK && (support & (D3D11_FORMAT_SUPPORT_TEXTURECUBE | D3D11_FORMAT_SUPPORT_TEXTURE3D))
                == (D3D11_FORMAT_SUPPORT_TEXTURECUBE | D3D11_FORMAT_SUPPORT_TEXTURE3D),
                "Texture dimension caps format %u: %#lx %#x\n", formats[i], hr, support);
        trace("Testing texture format %u\n", formats[i]);
        TestCube(device, context, formats[i]);
        TestVolume(device, context, formats[i]);
    }
    context->ClearState();
    context->Flush();
    context->Release();
    device->Release();
    FreeLibrary(runtime);
}

START_TEST(shader_msad)
{
    static const DWORD bytecode[] = {
        0x43425844, 0, 0, 0, 0, 1, 0xd8, 1, 36, 0x58454853, 172,
        0x00000050, 43,
        0x02000068, 1,                      // dcl_temps
        0x03000065, 0x001020f2, 0,         // dcl_output o0
        0x120000d5, 0x001000f2, 0,         // msad r0
        0x4002, 0x04030001, 0, 1, 0xffffffff,
        0x4002, 0x0901ff05, 0xffffffff, 255, 0,
        0x4002, 7, 123, 0xfffffff0, 5,
        0x0a000020, 0x001000f2, 0, 0x00100e46, 0, 0x4002, 18, 123, 0xffffffff, 1025,
        0x07000001, 0x001020f2, 0, 0x00100e46, 0, 0x4001, 0x3f800000,
        0x0100003e,
    };
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        TestSample(device, context, NULL, NULL, 0xffffffff, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                   1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                   bytecode, sizeof(bytecode));
    });
}

static void TestMultisampleComputeLoad(ID3D11Device *device, ID3D11DeviceContext *context,
                                      ID3D11ShaderResourceView *texture, UINT samples, UINT mask)
{
    static const char source[] =
        "Texture2DMS<float4> t : register(t0); RWByteAddressBuffer result : register(u0);"
        "[numthreads(1,1,1)] void main(uint3 id : SV_DispatchThreadID) {"
        "  float4 c = t.Load(int2(0,0), id.x);"
        "  result.Store(4 * id.x, (uint)(255 * c.g) | ((uint)(255 * c.a) << 8));"
        "}";
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
        GetProcAddress(compiler, "D3DCompile")) : NULL;
    if (!compile)
    {
        skip("Compute shader compiler unavailable\n");
        if (compiler) FreeLibrary(compiler);
        return;
    }
    ID3DBlob *code = NULL;
    ID3D11ComputeShader *shader = NULL;
    ID3D11Buffer *result = NULL, *staging = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    D3D11_BUFFER_DESC desc = {4 * (samples + 1), D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
                            0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS, 0};
    D3D11_UNORDERED_ACCESS_VIEW_DESC view = {};
    view.Format = DXGI_FORMAT_R32_TYPELESS;
    view.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    view.Buffer.NumElements = samples + 1;
    view.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;

    HRESULT hr = compile(source, sizeof(source) - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &code, NULL);
    ok(hr == S_OK, "Compile MSAA compute Load: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &shader);
    ok(hr == S_OK, "Create MSAA compute Load shader: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateBuffer(&desc, NULL, &result);
    ok(hr == S_OK, "Create MSAA compute output: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    hr = device->CreateUnorderedAccessView(result, &view, &uav);
    ok(hr == S_OK, "Create MSAA compute UAV: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateBuffer(&desc, NULL, &staging);
    ok(hr == S_OK, "Create MSAA compute readback: %#lx\n", hr);
    if (FAILED(hr)) goto cleanup;

    context->CSSetShader(shader, NULL, 0);
    context->CSSetShaderResources(0, 1, &texture);
    context->CSSetUnorderedAccessViews(0, 1, &uav, NULL);
    context->Dispatch(samples + 1, 1, 1);
    context->ClearState();
    context->CopyResource(staging, result);
    hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped);
    ok(hr == S_OK, "Map MSAA compute result: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const UINT *values = static_cast<const UINT *>(mapped.pData);
        for (UINT i = 0; i <= samples; ++i)
        {
            UINT expected = mask & (1u << i) ? 0xffff : 0;
            ok(values[i] == expected, "%u-sample compute Load index %u: %#x, expected %#x\n",
               samples, i, values[i], expected);
        }
        context->Unmap(staging, 0);
    }

cleanup:
    if (staging) staging->Release();
    if (uav) uav->Release();
    if (result) result->Release();
    if (shader) shader->Release();
    if (code) code->Release();
    FreeLibrary(compiler);
}

static UINT64 MsaaPackedRed(DXGI_FORMAT format, UINT samples)
{
    switch (format)
    {
    case DXGI_FORMAT_R8_UNORM:
    case DXGI_FORMAT_R8G8_UNORM:
        return (255u + samples / 2) / samples;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return ((3u + samples / 2) / samples << 30) | ((1023u + samples / 2) / samples);
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return samples == 1 ? 0x3c0 : samples == 4 ? 0x340 : 0x300;
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R16_UNORM:
        return (65535u + samples / 2) / samples;
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16_FLOAT:
        return samples == 1 ? 0x3c00 : samples == 4 ? 0x3400 : 0x3000;
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
        return samples == 1 ? 0x3f800000 : samples == 4 ? 0x3e800000 : 0x3e000000;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    {
        const UINT64 red = MsaaPackedRed(format == DXGI_FORMAT_R16G16B16A16_UNORM ?
            DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R16G16_FLOAT, samples);
        return red | red << 48;
    }
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        return 0xffff0000;
    default:
        return 0xff0000ff;
    }
}

static void TestMultisampleRtvCopy(ID3D11Device *device, ID3D11DeviceContext *context,
                                   DXGI_FORMAT format, UINT samples, bool predicated = false)
{
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = 137; desc.Height = 65;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = samples;
    desc.SampleDesc.Quality = D3D11_STANDARD_MULTISAMPLE_PATTERN;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D *surfaces[4] = {};
    ID3D11RenderTargetView *views[2] = {};

    for (UINT i = 0; i < ARRAYSIZE(surfaces); ++i)
    {
        if (i == 2)
        {
            desc.SampleDesc.Count = 1;
            desc.SampleDesc.Quality = 0;
            desc.BindFlags = 0;
        }
        if (i == 3)
        {
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        }
        HRESULT hr = device->CreateTexture2D(&desc, NULL, &surfaces[i]);
        ok(hr == S_OK && surfaces[i], "MSAA copy/resolve surface %u (%u samples): %#lx\n", i, samples, hr);
        if (!surfaces[i]) break;
        if (i < ARRAYSIZE(views))
        {
            hr = device->CreateRenderTargetView(surfaces[i], NULL, &views[i]);
            ok(hr == S_OK && views[i], "MSAA copy/resolve view %u: %#lx\n", i, hr);
        }
    }
    if (surfaces[3] && views[0] && views[1])
    {
        static const FLOAT red[] = {1, 0, 0, 1}, black[] = {0, 0, 0, 0};
        const UINT64 expected = MsaaPackedRed(format, 1);
        const UINT64 expected_high = format == DXGI_FORMAT_R32G32B32A32_FLOAT ? expected << 32 : 0;
        context->ClearRenderTargetView(views[0], red);
        context->ClearRenderTargetView(views[1], black);
        context->CopyResource(surfaces[1], surfaces[0]);
        context->ClearRenderTargetView(views[0], black);
        context->ResolveSubresource(surfaces[2], 0, surfaces[1], 0, desc.Format);
        const auto check = [&](UINT64 low_expected, UINT64 high_expected, const char *phase)
        {
            context->CopyResource(surfaces[3], surfaces[2]);
            D3D11_MAPPED_SUBRESOURCE mapped;
            HRESULT hr = context->Map(surfaces[3], 0, D3D11_MAP_READ, 0, &mapped);
            ok(hr == S_OK, "%s map: %#lx\n", phase, hr);
            if (SUCCEEDED(hr))
            {
                UINT bad = 0;
                for (UINT y = 0; y < desc.Height; ++y)
                {
                    const BYTE *row = static_cast<const BYTE *>(mapped.pData) + y * mapped.RowPitch;
                    for (UINT x = 0; x < desc.Width; ++x)
                    {
                        UINT64 high;
                        UINT64 pixel = ReadTestColor(row, x, format, &high);
                        bad += pixel != low_expected || high != high_expected;
                    }
                }
                ok(!bad, "%s %ux format %u: %u incorrect pixels\n", phase, samples, format, bad);
                context->Unmap(surfaces[3], 0);
            }
        };
        check(expected, expected_high, "MSAA copy/resolve");
        if (predicated)
        {
            const D3D11_QUERY_DESC query = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
            ID3D11Predicate *predicate = NULL;
            HRESULT hr = device->CreatePredicate(&query, &predicate);
            ok(hr == S_OK && predicate, "Create MSAA resolve predicate: %#lx\n", hr);
            if (predicate)
            {
                context->Begin(predicate);
                context->End(predicate);
                context->SetPredication(predicate, FALSE);
                context->ResolveSubresource(surfaces[2], 0, surfaces[0], 0, desc.Format);
                context->SetPredication(NULL, FALSE);
                check(expected, expected_high, "Predicated-off resolve");
                context->SetPredication(predicate, TRUE);
                context->ResolveSubresource(surfaces[2], 0, surfaces[0], 0, desc.Format);
                context->SetPredication(NULL, FALSE);
                check(0, 0, "Predicated-on resolve");
                predicate->Release();
            }
        }
    }
    for (auto view : views) if (view) view->Release();
    for (auto surface : surfaces) if (surface) surface->Release();
}

static void TestMultisamplePositions(ID3D11Device *device, ID3D11DeviceContext *context, DXGI_FORMAT format,
                                    UINT samples, bool center = false)
{
    static const int positions4[][2] = {{-2, -6}, {6, -2}, {-6, 2}, {2, 6}};
    static const int positions8[][2] = {{1, -3}, {-1, 3}, {5, 1}, {-3, -5}, {-5, 5}, {-7, -1}, {3, 7}, {7, -7}};
    const auto positions = samples == 4 ? positions4 : positions8;
    const UINT quality = center ? D3D11_CENTER_MULTISAMPLE_PATTERN : D3D11_STANDARD_MULTISAMPLE_PATTERN;
    const D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, format, {samples, quality},
        D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK && texture, "Standard MSAA pattern format %u, samples %u: %#lx\n", format, samples, hr);
    if (!texture) return;
    ID3D11ShaderResourceView *srv = NULL;
    hr = device->CreateShaderResourceView(texture, NULL, &srv);
    ok(hr == S_OK && srv, "Standard MSAA pattern SRV: %#lx\n", hr);
    if (srv)
    {
        for (UINT sample = 0; sample < samples; ++sample)
        {
            const DWORD shader[] = {
                0x43425844, 0, 0, 0, 0, 1, 0xb4, 1, 36, 0x58454853, 0x88,
                0x00000050, 34,
                0x02000068, 1,
                0x03000065, 0x001020f2, 0,
                0x04002058, 0x00107000, 0, 0x5555, // dcl_resource_texture2dms t0
                0x0700006e, 0x00100032, 0, 0x00107046, 0, 0x00004001, sample, // sample_pos
                0x07000000, 0x00102032, 0, 0x00100e46, 0, 0x00004001, 0x3f000000,
                0x08000036, 0x001020c2, 0, 0x00004002, 0, 0, 0, 0x3f800000,
                0x0100003e,
            };
            UINT r = center ? 128 : ((positions[sample][0] + 8) * 255 + 8) / 16;
            UINT g = center ? 128 : ((positions[sample][1] + 8) * 255 + 8) / 16;
            trace("%s MSAA positions, format %u, sample %u/%u\n", center ? "Center" : "Standard", format, sample, samples);
            TestSample(device, context, srv, NULL, 0xff000000 | g << 8 | r, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                       1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER, shader, sizeof(shader));
        }
        srv->Release();
    }
    texture->Release();
}

static void TestMultisampleCopyAndClear(ID3D11Device *device, ID3D11DeviceContext *context,
                                      ID3D11Texture2D *source, UINT mask)
{
    D3D11_TEXTURE2D_DESC desc;
    source->GetDesc(&desc);
    ID3D11Texture2D *target = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &target);
    ok(hr == S_OK && target, "MSAA copy target (%u samples, format %u): %#lx\n",
       desc.SampleDesc.Count, desc.Format, hr);
    if (!target) return;

    hr = device->CreateRenderTargetView(target, NULL, &rtv);
    ok(hr == S_OK && rtv, "MSAA copy target RTV: %#lx\n", hr);
    hr = device->CreateShaderResourceView(target, NULL, &srv);
    ok(hr == S_OK && srv, "MSAA copy target SRV: %#lx\n", hr);
    if (rtv && srv)
    {
        static const FLOAT red[] = {1.0f, 0.0f, 0.0f, 1.0f};
        context->ClearRenderTargetView(rtv, red);
        context->CopyResource(target, source);

        char shader[256];
        for (UINT sample = 0; sample < desc.SampleDesc.Count; ++sample)
        {
            sprintf(shader, "Texture2DMS<float4,%u> t : register(t0);"
                    "float4 main() : SV_Target { return t.Load(int2(0,0), %u); }",
                    desc.SampleDesc.Count, sample);
            trace("MSAA CopyResource, format %u, sample %u/%u\n", desc.Format, sample, desc.SampleDesc.Count);
            TestSample(device, context, srv, shader, (mask & (1u << sample)) ? 0xff00ff00 : 0);
        }

        context->ClearRenderTargetView(rtv, red);
        for (UINT sample = 0; sample < desc.SampleDesc.Count; ++sample)
        {
            sprintf(shader, "Texture2DMS<float4,%u> t : register(t0);"
                    "float4 main() : SV_Target { return t.Load(int2(0,0), %u); }",
                    desc.SampleDesc.Count, sample);
            trace("MSAA ClearRenderTargetView, format %u, sample %u/%u\n", desc.Format, sample, desc.SampleDesc.Count);
            TestSample(device, context, srv, shader, 0xff0000ff);
        }
    }
    if (srv) srv->Release();
    if (rtv) rtv->Release();
    target->Release();
}

START_TEST(multisample)
{
    typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE,
            UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HMODULE runtime = LoadLibraryW(L"d3d11.dll");
    CREATE_DEVICE create = runtime ? reinterpret_cast<CREATE_DEVICE>(GetProcAddress(runtime, "D3D11CreateDevice")) : NULL;
    if (!create) { skip("D3D11 unavailable\n"); return; }
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    HRESULT hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
    if (FAILED(hr)) { skip("Hardware D3D11 unavailable: %#lx\n", hr); FreeLibrary(runtime); return; }
    const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
    const UINT sample_counts[] = {4, 8};
    WCHAR opt_in[2];
    const bool experimental_rtv = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", opt_in,
        ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
    const bool require_msaa = GetEnvironmentVariableW(L"LIBERNT_TEST_PS4_MSAA_UNORM8", opt_in,
        ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
    for (UINT i = 0; i < ARRAYSIZE(formats); ++i)
    {
        UINT quality = 0, support = 0;
        hr = device->CheckMultisampleQualityLevels(formats[i], 1, &quality);
        ok(hr == S_OK && quality > 0, "Single sample format %u: %#lx quality %u\n", formats[i], hr, quality);
        for (UINT samples : sample_counts)
        {
            quality = 0;
            hr = device->CheckMultisampleQualityLevels(formats[i], samples, &quality);
            ok(hr == S_OK, "%u samples format %u: %#lx\n", samples, formats[i], hr);
            if (experimental_rtv || require_msaa)
                ok(quality > 0, "RTV format %u must support %u samples\n", formats[i], samples);
            if (!quality) { skip("Format %u has no %u-sample support\n", formats[i], samples); continue; }
            hr = device->CheckFormatSupport(formats[i], &support);
            ok(hr == S_OK && (support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET),
                    "Multisample render-target caps %u: %#lx %#x\n", formats[i], hr, support);
            if (experimental_rtv)
            {
                const char *green = "float4 main() : SV_Target { return float4(0,1,0,1); }";
                const char *red = "float4 main() : SV_Target { return float4(1,0,0,1); }";
                TestSample(device, context, NULL, green, 0xff00ff00, samples, ~0u, formats[i], 137, 65);
                const UINT value = samples == 4 ? 0x40 : 0x20;
                const UINT expected = (value << 24) | (value << (formats[i] == DXGI_FORMAT_B8G8R8A8_UNORM ? 16 : 0));
                TestSample(device, context, NULL, red, expected,
                           samples, 1u << (samples - 1), formats[i], 137, 65);
                TestSample(device, context, NULL, green, 0, samples, 0, formats[i], 137, 65);
            }
            ok(hr == S_OK && (support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD),
                    "Multisample shader-load caps %u: %#lx %#x\n", formats[i], hr, support);

            // Two samples receive green. Resolve must average all samples.
            const UINT mask = samples == 4 ? 0x5 : 0x81;
            ID3D11Texture2D *texture = NULL;
            TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                    samples == 4 ? 0x80008000 : 0x40004000, samples, mask,
                    formats[i], 1, 1, DXGI_FORMAT_UNKNOWN, 0, &texture);
            if (!texture) continue;
            ID3D11ShaderResourceView *view = NULL;
            hr = device->CreateShaderResourceView(texture, NULL, &view);
            ok(hr == S_OK && view, "%u-sample shader view format %u: %#lx\n", samples, formats[i], hr);
            if (view)
            {
                UINT pixels[8] = {};
                char source[256];
                for (UINT sample = 0; sample < samples; ++sample)
                {
                    pixels[sample] = (mask & (1u << sample)) ? 0xff00ff00 : 0;
                    sprintf(source, "Texture2DMS<float4,%u> t : register(t0);"
                            "float4 main(float4 p : SV_Position) : SV_Target {"
                            "return t.Load(int2(0,0), %u); }", samples, sample);
                    TestSample(device, context, view, source, pixels[sample]);
                }
                sprintf(source, "Texture2DMS<float4,%u> t : register(t0);"
                        "float4 main() : SV_Target { return t.Load(int2(0,0), %u); }", samples, samples);
                TestSample(device, context, view, source, 0);
                const UINT bounds_pixels[] = {0, 0, 0, 0, 0xff00ff00, 0, 0, 0, 0};
                sprintf(source, "Texture2DMS<float4,%u> t : register(t0);"
                        "float4 main(float4 p : SV_Position) : SV_Target {"
                        "return t.Load(int2(p.xy) - int2(1,1), 0); }", samples);
                TestSample(device, context, view, source, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                        3, 3, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                        NULL, 0, NULL, 0, bounds_pixels);
                sprintf(source, "Texture2DMS<float4,%u> t : register(t0);"
                        "float4 main() : SV_Target { uint w,h,n; t.GetDimensions(w,h,n);"
                        "return (w==1 && h==1 && n==%u) ? float4(0,1,0,1) : float4(1,0,0,1); }",
                        samples, samples);
                TestSample(device, context, view, source, 0xff00ff00);
                if (device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0)
                {
                    sprintf(source, "Texture2DMS<float4,%u> t : register(t0);"
                            "float4 main(float4 p : SV_Position) : SV_Target {"
                            "return t.Load(int2(0,0), (uint)p.x); }", samples);
                    trace("Loading %u samples of format %u with a dynamic index\n", samples, formats[i]);
                    TestSample(device, context, view, source, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                            samples, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                            NULL, 0, NULL, 0, pixels);
                    TestMultisampleComputeLoad(device, context, view, samples, mask);
                }
                view->Release();
            }
            TestMultisampleCopyAndClear(device, context, texture, mask);
            if (device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0)
                TestMultisamplePositions(device, context, formats[i], samples);
            texture->Release();
        }
    }
    context->ClearState();
    context->Flush();
    context->Release();
    device->Release();
    FreeLibrary(runtime);
}

START_TEST(multisample_rtv_copy)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        WCHAR opt_in[2];
        const bool experimental = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", opt_in,
            ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
        const UINT sample_counts[] = {4, 8};
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
        for (auto format : formats)
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
            ok(hr == S_OK, "MSAA copy format %u, %u samples: %#lx\n", format, samples, hr);
            if (experimental) ok(quality > 0, "Experimental RTV copy format %u requires %u samples\n", format, samples);
            if (quality) TestMultisampleRtvCopy(device, context, format, samples);
            else skip("No %u-sample RTV copy for format %u\n", samples, format);
        }
    });
}

static void TestMultisampleRtvArray(ID3D11Device *device, ID3D11DeviceContext *context,
                                  DXGI_FORMAT format, UINT samples, ID3D11VertexShader *vs, ID3D11PixelShader *ps)
{
    static const FLOAT black[] = {0, 0, 0, 1}, green[] = {0, 1, 0, 1}, blue[] = {0, 0, 1, 1};
    static const UINT first[] = {0, 1, 2, 3}, counts[] = {4, 2, 1, 1};
    const UINT red_packed = format == DXGI_FORMAT_R8G8B8A8_UNORM ? 0xff0000ff : 0xffff0000;
    const UINT blue_packed = format == DXGI_FORMAT_R8G8B8A8_UNORM ? 0xffff0000 : 0xff0000ff;
    const UINT expected[] = {0xff000000, 0xff00ff00, red_packed, blue_packed};
    D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 4, format, {samples, 0},
                                D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    const D3D11_VIEWPORT viewport = {0, 0, static_cast<FLOAT>(desc.Width), static_cast<FLOAT>(desc.Height), 0, 1};
    ID3D11Texture2D *src = NULL, *copy = NULL, *resolved = NULL, *staging = NULL;
    ID3D11RenderTargetView *views[ARRAYSIZE(first)] = {}, *invalid = NULL;
    D3D11_RENDER_TARGET_VIEW_DESC view_desc = {};
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &src);
    ok(hr == S_OK, "Create %ux MSAA array, format %u: %#lx\n", samples, format, hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateTexture2D(&desc, NULL, &copy);
    ok(hr == S_OK, "Create %ux MSAA array copy: %#lx\n", samples, hr);
    if (FAILED(hr)) goto done;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = 0;
    hr = device->CreateTexture2D(&desc, NULL, &resolved);
    ok(hr == S_OK, "Create resolve target: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK, "Create readback target: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    view_desc.Format = format;
    view_desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
    for (UINT i = 0; i < ARRAYSIZE(views); ++i)
    {
        view_desc.Texture2DMSArray.FirstArraySlice = first[i];
        view_desc.Texture2DMSArray.ArraySize = counts[i];
        hr = device->CreateRenderTargetView(src, &view_desc, &views[i]);
        ok(hr == S_OK, "Create RTV [%u, %u): %#lx\n", first[i], first[i] + counts[i], hr);
        if (FAILED(hr)) goto done;
    }
    view_desc.Texture2DMSArray.ArraySize = 2;
    hr = device->CreateRenderTargetView(src, &view_desc, &invalid);
    ok(hr == E_INVALIDARG && !invalid, "RTV past final layer returned %#lx, view %p\n", hr, invalid);

    context->ClearRenderTargetView(views[0], black);
    context->ClearRenderTargetView(views[3], blue);
    context->ClearRenderTargetView(views[1], green);
    context->RSSetViewports(1, &viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs, NULL, 0);
    context->PSSetShader(ps, NULL, 0);
    context->OMSetRenderTargets(1, &views[2], NULL);
    context->Draw(3, 0);
    context->OMSetRenderTargets(0, NULL, NULL);
    context->CopyResource(copy, src);

    for (UINT i = 0; i < ARRAYSIZE(expected); ++i)
        context->ResolveSubresource(resolved, (i + 1) % ARRAYSIZE(expected), copy, i, format);
    context->CopyResource(staging, resolved);
    for (UINT i = 0; i < ARRAYSIZE(expected); ++i)
    {
        const UINT layer = (i + 1) % ARRAYSIZE(expected);
        D3D11_MAPPED_SUBRESOURCE mapped;
        hr = context->Map(staging, layer, D3D11_MAP_READ, 0, &mapped);
        ok(hr == S_OK, "Map layer %u of %ux MSAA array: %#lx\n", i, samples, hr);
        if (FAILED(hr)) break;
        UINT bad = 0;
        for (UINT y = 0; y < desc.Height; ++y)
        {
            const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(mapped.pData) + y * mapped.RowPitch);
            for (UINT x = 0; x < desc.Width; ++x)
                bad += row[x] != expected[i];
        }
        ok(!bad, "%ux MSAA array format %u layer %u: %u incorrect pixels\n", samples, format, i, bad);
        context->Unmap(staging, layer);
    }

done:
    if (invalid) invalid->Release();
    for (auto view : views) if (view) view->Release();
    if (staging) staging->Release();
    if (resolved) resolved->Release();
    if (copy) copy->Release();
    if (src) src->Release();
}

START_TEST(multisample_rtv_array)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        static const char pixel_shader[] = "float4 main():SV_Target {return float4(1,0,0,1);}";
        HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
                GetProcAddress(compiler, "D3DCompile")) : NULL;
        ID3D11VertexShader *vs = NULL;
        ID3D11PixelShader *ps = NULL;
        if (compile)
        {
            if (ID3DBlob *code = CompileTestShader(compile, fullscreen_vs, "vs_5_0"))
            {
                HRESULT hr = device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &vs);
                ok(hr == S_OK, "Create MSAA array VS: %#lx\n", hr);
                code->Release();
            }
            if (ID3DBlob *code = CompileTestShader(compile, pixel_shader, "ps_5_0"))
            {
                HRESULT hr = device->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), NULL, &ps);
                ok(hr == S_OK, "Create MSAA array PS: %#lx\n", hr);
                code->Release();
            }
        }
        else skip("Shader compiler unavailable\n");

        if (vs && ps)
        {
            const UINT sample_counts[] = {4, 8};
            const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
            WCHAR opt_in[2];
            const bool experimental = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", opt_in,
                ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
            for (auto format : formats)
            for (UINT samples : sample_counts)
            {
                UINT quality = 0;
                HRESULT hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
                ok(hr == S_OK, "MSAA array quality format %u, %u samples: %#lx\n", format, samples, hr);
                if (experimental) ok(quality > 0, "Experimental RTV array format %u requires %u samples\n", format, samples);
                if (quality) TestMultisampleRtvArray(device, context, format, samples, vs, ps);
                else skip("No %u-sample RTV array for format %u\n", samples, format);
            }
        }
        context->ClearState();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (compiler) FreeLibrary(compiler);
    });
}

START_TEST(multisample_srv_array)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
        const UINT sample_counts[] = {4, 8};
        const FLOAT colors[4][4] = {{0, 0, 1, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}, {1, 1, 1, 1}};
        const UINT expected[] = {0, 0xff0000ff, 0xff00ff00, 0};
        for (auto format : formats)
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
            ok(hr == S_OK, "Array SRV quality format %u at %ux: %#lx\n", format, samples, hr);
            if (!quality) { skip("No %ux support for format %u\n", samples, format); continue; }
            const D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 4, format, {samples, 0},
                D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
            ID3D11Texture2D *texture = NULL;
            hr = device->CreateTexture2D(&desc, NULL, &texture);
            ok(hr == S_OK, "Create MSAA array with RTV and SRV binds: %#lx\n", hr);
            if (FAILED(hr)) continue;
            ID3D11ShaderResourceView *srv = NULL;
            D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = format;
            sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY;
            sd.Texture2DMSArray = {1, 2};
            hr = device->CreateShaderResourceView(texture, &sd, &srv);
            ok(hr == S_OK, "Create MSAA array SRV for slices [1,3): %#lx\n", hr);
            if (SUCCEEDED(hr))
            {
                bool initialized = true;
                for (UINT i = 0; i < ARRAYSIZE(colors); ++i)
                {
                    D3D11_RENDER_TARGET_VIEW_DESC rd = {};
                    rd.Format = format;
                    rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
                    rd.Texture2DMSArray = {i, 1};
                    ID3D11RenderTargetView *rtv = NULL;
                    hr = device->CreateRenderTargetView(texture, &rd, &rtv);
                    ok(hr == S_OK, "Create MSAA array RTV for slice %u: %#lx\n", i, hr);
                    if (FAILED(hr)) { initialized = false; break; }
                    context->ClearRenderTargetView(rtv, colors[i]);
                    rtv->Release();
                }
                if (initialized)
                {
                    char shader[512];
                    sprintf(shader, "Texture2DMSArray<float4,%u> t : register(t0);"
                            "float4 main(float4 p : SV_Position) : SV_Target {"
                            "uint w,h,l,n; t.GetDimensions(w,h,l,n);"
                            "if (w!=137 || h!=65 || l!=2 || n!=%u) return float4(1,1,1,1);"
                            "return t.Load(int3(136,64,int(p.x)-1),n-1); }", samples, samples);
                    TestSample(device, context, srv, shader, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                            ARRAYSIZE(expected), 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0",
                            D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, expected);
                }
                srv->Release();
            }
            texture->Release();
        }
    });
}

static void TestMultisampleDepthTarget(ID3D11Device *device, ID3D11DeviceContext *context,
                                      DXGI_FORMAT format, UINT samples, bool copy)
{
    const D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 1, format, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *texture = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK && texture, "Create MSAA depth texture format %u, %u samples: %#lx\n", format, samples, hr);
    if (!texture) return;
    ID3D11DepthStencilView *view = NULL;
    hr = device->CreateDepthStencilView(texture, NULL, &view);
    ok(hr == S_OK && view, "Create MSAA depth view format %u, %u samples: %#lx\n", format, samples, hr);
    if (view)
    {
        D3D11_DEPTH_STENCIL_DESC state = {};
        state.DepthEnable = TRUE;
        state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        state.DepthFunc = D3D11_COMPARISON_LESS;
        state.StencilReadMask = state.StencilWriteMask = 0xff;
        state.FrontFace = state.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
            D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_EQUAL};
        ID3D11DepthStencilState *depth_state = NULL, *stencil_state = NULL;
        hr = device->CreateDepthStencilState(&state, &depth_state);
        ok(hr == S_OK, "Create MSAA depth state: %#lx\n", hr);
        const auto draw = [&](ID3D11DepthStencilState *ds, UINT mask, UINT expected)
        {
            const SampleDepthBinding binding = {view, ds, 0x37};
            TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                       expected, samples, mask, DXGI_FORMAT_R8G8B8A8_UNORM, desc.Width, desc.Height,
                       DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                       NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                       D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &binding);
        };
        if (depth_state)
        {
            context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 0, 0);
            draw(depth_state, ~0u, 0);
            context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 1, 0);
            draw(depth_state, 0x55, 0x80008000);
            draw(depth_state, ~0u, 0x80008000);
            if (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
            {
                state.StencilEnable = TRUE;
                hr = device->CreateDepthStencilState(&state, &stencil_state);
                ok(hr == S_OK, "Create MSAA stencil state: %#lx\n", hr);
                if (stencil_state)
                {
                    context->ClearDepthStencilView(view, D3D11_CLEAR_STENCIL, 1, 0x37);
                    draw(stencil_state, ~0u, 0);
                    context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 1, 0);
                    draw(stencil_state, ~0u, 0xff00ff00);
                }
            }
            if (copy)
            {
                ID3D11Texture2D *target = NULL;
                ID3D11DepthStencilView *target_view = NULL;
                const bool has_stencil = format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                hr = device->CreateTexture2D(&desc, NULL, &target);
                ok(hr == S_OK && target, "Create MSAA depth copy target: %#lx\n", hr);
                if (target)
                {
                    hr = device->CreateDepthStencilView(target, NULL, &target_view);
                    ok(hr == S_OK && target_view, "Create MSAA depth copy view: %#lx\n", hr);
                }
                if (target_view && (!has_stencil || stencil_state))
                {
                    UINT clear = D3D11_CLEAR_DEPTH | (has_stencil ? D3D11_CLEAR_STENCIL : 0U);
                    context->ClearDepthStencilView(view, clear, 1, 0x37);
                    draw(depth_state, 0x55, 0x80008000);
                    context->ClearDepthStencilView(target_view, clear, 0, 0);
                    context->CopyResource(target, texture);
                    context->ClearDepthStencilView(view, clear, 0, 0);
                    const SampleDepthBinding binding = {target_view, has_stencil ? stencil_state : depth_state, 0x37};
                    TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                               0x80008000, samples, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, desc.Width, desc.Height,
                               DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                               NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                               D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &binding);
                }
                if (target_view) target_view->Release();
                if (target) target->Release();
            }
        }
        if (stencil_state) stencil_state->Release();
        if (depth_state) depth_state->Release();
        view->Release();
    }
    texture->Release();
}

static void TestMultisampleDepthArray(ID3D11Device *device, ID3D11DeviceContext *context,
                                      DXGI_FORMAT format, UINT samples)
{
    const D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 3, format, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *texture = NULL;
    ID3D11DepthStencilView *views[3] = {}, *invalid = NULL;
    ID3D11DepthStencilState *depth = NULL, *stencil = NULL;
    D3D11_DEPTH_STENCIL_VIEW_DESC view_desc = {};
    D3D11_DEPTH_STENCIL_DESC state = {};
    const UINT ref = 0x37;
    const auto draw = [&](UINT layer, ID3D11DepthStencilState *ds, bool pass)
    {
        trace("MSAA DSV array format %u, %u samples, layer %u, %s test, expect %s\n",
              format, samples, layer, ds == depth ? "depth" : "stencil", pass ? "pass" : "fail");
        const SampleDepthBinding binding = {views[layer], ds, ref};
        TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                   pass ? 0xff00ff00 : 0, samples, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, desc.Width, desc.Height,
                   DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &binding);
    };
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create %ux MSAA depth array, format %u: %#lx\n", samples, format, hr);
    if (FAILED(hr)) goto done;
    view_desc.Format = format;
    view_desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY;
    view_desc.Texture2DMSArray.ArraySize = 1;
    for (UINT i = 0; i < ARRAYSIZE(views); ++i)
    {
        view_desc.Texture2DMSArray.FirstArraySlice = i;
        hr = device->CreateDepthStencilView(texture, &view_desc, &views[i]);
        ok(hr == S_OK, "Create MSAA DSV array view for layer %u: %#lx\n", i, hr);
        if (FAILED(hr)) goto done;
    }
    view_desc.Texture2DMSArray.FirstArraySlice = desc.ArraySize;
    hr = device->CreateDepthStencilView(texture, &view_desc, &invalid);
    ok(hr == E_INVALIDARG && !invalid, "MSAA DSV past final layer returned %#lx, view %p\n", hr, invalid);

    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    state.DepthFunc = D3D11_COMPARISON_LESS;
    state.FrontFace = state.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
        D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_EQUAL};
    hr = device->CreateDepthStencilState(&state, &depth);
    ok(hr == S_OK, "Create MSAA array depth state: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    context->ClearDepthStencilView(views[0], D3D11_CLEAR_DEPTH, 1, 0);
    context->ClearDepthStencilView(views[1], D3D11_CLEAR_DEPTH, 0, 0);
    context->ClearDepthStencilView(views[2], D3D11_CLEAR_DEPTH, 1, 0);
    draw(1, depth, false);
    draw(0, depth, true);
    draw(2, depth, true);
    draw(0, depth, false);

    if (format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
    {
        state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        state.StencilEnable = TRUE;
        state.StencilReadMask = 0xff;
        hr = device->CreateDepthStencilState(&state, &stencil);
        ok(hr == S_OK, "Create MSAA array stencil state: %#lx\n", hr);
        if (FAILED(hr)) goto done;
        const UINT clear = D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL;
        context->ClearDepthStencilView(views[0], clear, 1, ref);
        context->ClearDepthStencilView(views[1], clear, 1, 0);
        context->ClearDepthStencilView(views[2], clear, 1, ref);
        draw(2, stencil, true);
        context->ClearDepthStencilView(views[2], D3D11_CLEAR_STENCIL, 0, 0);
        draw(0, stencil, true);
        draw(1, stencil, false);
        draw(2, stencil, false);
    }

done:
    if (invalid) invalid->Release();
    if (stencil) stencil->Release();
    if (depth) depth->Release();
    for (auto view : views) if (view) view->Release();
    if (texture) texture->Release();
}

enum class MultisampleDepthCase { Draw, Copy, Array };

static void RunMultisampleDepthTargets(ID3D11Device *device, ID3D11DeviceContext *context, MultisampleDepthCase test)
{
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_D16_UNORM, DXGI_FORMAT_D32_FLOAT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT};
        const UINT sample_counts[] = {4, 8};
        WCHAR opt_in[2];
        const bool experimental = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", opt_in,
            ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
        for (UINT samples : sample_counts)
        {
            UINT color_quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &color_quality);
            ok(hr == S_OK, "MSAA color quality for depth test, %u samples: %#lx\n", samples, hr);
            for (auto format : formats)
            {
                UINT quality = 0;
                hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
                ok(hr == S_OK, "MSAA depth quality format %u, %u samples: %#lx\n", format, samples, hr);
                if (experimental) ok(quality && color_quality, "Experimental MSAA DSV format %u, %u samples\n", format, samples);
                if (!quality || !color_quality)
                    skip("No matching %u-sample depth/color support for format %u\n", samples, format);
                else if (test == MultisampleDepthCase::Array)
                    TestMultisampleDepthArray(device, context, format, samples);
                else
                    TestMultisampleDepthTarget(device, context, format, samples, test == MultisampleDepthCase::Copy);
            }
        }
}

START_TEST(multisample_dsv)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        RunMultisampleDepthTargets(device, context, MultisampleDepthCase::Draw);
    });
}

START_TEST(multisample_dsv_array)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        RunMultisampleDepthTargets(device, context, MultisampleDepthCase::Array);
    });
}

static void TestMultisampleDepthPrecision(ID3D11Device *device, ID3D11DeviceContext *context,
                                          DXGI_FORMAT format, UINT samples)
{
    static const char green[] = "float4 main() : SV_Target { return float4(0,1,0,1); }";
    static const struct
    {
        const char *name;
        UINT bits;
        bool rounds_to_zero;
    } cases[] = {
        {"sub-LSB", 0x32000000, true},   // 2^-27, under half a D24 LSB
        {"above-LSB", 0x34000000, false}, // 2^-23, roughly two D24 LSBs
    };
    const D3D11_TEXTURE2D_DESC desc = {1, 1, 1, 1, format, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0};
    ID3D11Texture2D *texture = NULL;
    ID3D11DepthStencilView *view = NULL;
    ID3D11DepthStencilState *write = NULL, *equal = NULL;
    D3D11_DEPTH_STENCIL_DESC state = {};
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create precision depth texture format %u, %u samples: %#lx\n", format, samples, hr);
    if (FAILED(hr)) goto done;
    hr = device->CreateDepthStencilView(texture, NULL, &view);
    ok(hr == S_OK, "Create precision DSV: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    state.DepthFunc = D3D11_COMPARISON_ALWAYS;
    hr = device->CreateDepthStencilState(&state, &write);
    ok(hr == S_OK, "Create precision write state: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    state.DepthFunc = D3D11_COMPARISON_EQUAL;
    hr = device->CreateDepthStencilState(&state, &equal);
    ok(hr == S_OK, "Create precision compare state: %#lx\n", hr);
    if (FAILED(hr)) goto done;

    for (const auto &test : cases)
    {
        const bool zero = format == DXGI_FORMAT_D24_UNORM_S8_UINT && test.rounds_to_zero;
        const SampleDepthBinding compare = {view, equal, 0}, update = {view, write, 0};
        FLOAT depth;
        memcpy(&depth, &test.bits, sizeof(depth));
        char vs[256];
        SampleVertexBindings bindings = {};
        bindings.vertex_source = vs;
        sprintf(vs, "float4 main(uint id : SV_VertexID) : SV_Position {"
                "return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, asfloat(0x%08xu), 1.0);}", test.bits);

        trace("Depth precision clear: format %u, %u samples, %s\n", format, samples, test.name);
        context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, depth, 0);
        TestSample(device, context, NULL, green, zero ? 0xff00ff00 : 0, samples,
                   ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0",
                   D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &compare);

        trace("Depth precision write: format %u, %u samples, %s\n", format, samples, test.name);
        context->ClearDepthStencilView(view, D3D11_CLEAR_DEPTH, 0, 0);
        TestSample(device, context, NULL, green, 0x80008000, samples,
                   0x55, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0",
                   D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL, NULL, 0, 0, &bindings, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &update);
        TestSample(device, context, NULL, green, zero ? 0xff00ff00 : 0x80008000, samples,
                   ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0",
                   D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &compare);
    }

done:
    if (equal) equal->Release();
    if (write) write->Release();
    if (view) view->Release();
    if (texture) texture->Release();
}

START_TEST(multisample_dsv_precision)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_D24_UNORM_S8_UINT, DXGI_FORMAT_D32_FLOAT_S8X24_UINT};
        const UINT sample_counts[] = {4, 8};
        for (UINT samples : sample_counts)
        {
            UINT color_quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &color_quality);
            ok(hr == S_OK, "Precision color quality, %u samples: %#lx\n", samples, hr);
            for (auto format : formats)
            {
                UINT quality = 0;
                hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
                ok(hr == S_OK, "Precision depth quality format %u, %u samples: %#lx\n", format, samples, hr);
                if (quality && color_quality)
                    TestMultisampleDepthPrecision(device, context, format, samples);
                else
                    skip("No matching %u-sample depth/color precision path for format %u\n", samples, format);
            }
        }
    });
}

static void TestMultisampleDepthStencilPlanes(ID3D11Device *device, ID3D11DeviceContext *context,
                                              UINT samples, bool unorm, bool advertised)
{
    const DXGI_FORMAT resource = unorm ? DXGI_FORMAT_R24G8_TYPELESS : DXGI_FORMAT_R32G8X24_TYPELESS;
    const DXGI_FORMAT dsv_format = unorm ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    const DXGI_FORMAT depth_format = unorm ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    const DXGI_FORMAT stencil_format = unorm ? DXGI_FORMAT_X24_TYPELESS_G8_UINT : DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    const D3D11_TEXTURE2D_DESC td = {137, 65, 1, 1, resource, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_DEPTH_STENCIL_DESC state = {};
    ID3D11Texture2D *texture = NULL;
    ID3D11DepthStencilView *dsv = NULL;
    ID3D11ShaderResourceView *depth = NULL, *stencil = NULL, *wrong = NULL;
    ID3D11DepthStencilState *replace = NULL;
    HRESULT hr = device->CreateTexture2D(&td, NULL, &texture);
    if (FAILED(hr) && !advertised)
    {
        skip("Typeless depth/stencil format %u %ux unavailable: %#lx\n", resource, samples, hr);
        return;
    }
    ok(hr == S_OK, "Create typeless depth/stencil format %u %ux: %#lx\n", resource, samples, hr);
    if (FAILED(hr)) goto done;

    dd.Format = dsv_format;
    dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    hr = device->CreateDepthStencilView(texture, &dd, &dsv);
    ok(hr == S_OK, "Create typeless resource DSV %u %ux: %#lx\n", dd.Format, samples, hr);
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    sd.Format = depth_format;
    hr = device->CreateShaderResourceView(texture, &sd, &depth);
    ok(hr == S_OK, "Create MSAA depth plane SRV %u %ux: %#lx\n", sd.Format, samples, hr);
    sd.Format = stencil_format;
    hr = device->CreateShaderResourceView(texture, &sd, &stencil);
    ok(hr == S_OK, "Create MSAA stencil plane SRV %u %ux: %#lx\n", sd.Format, samples, hr);
    sd.Format = unorm ? DXGI_FORMAT_X32_TYPELESS_G8X24_UINT : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    hr = device->CreateShaderResourceView(texture, &sd, &wrong);
    ok(FAILED(hr), "Resource %u accepted cross-family stencil SRV %u %ux: %#lx\n", resource, sd.Format, samples, hr);
    if (!dsv || !depth || !stencil) goto done;

    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    state.DepthFunc = D3D11_COMPARISON_ALWAYS;
    state.StencilEnable = TRUE;
    state.StencilReadMask = state.StencilWriteMask = 0xff;
    state.FrontFace = state.BackFace = {D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP,
        D3D11_STENCIL_OP_REPLACE, D3D11_COMPARISON_ALWAYS};
    hr = device->CreateDepthStencilState(&state, &replace);
    ok(hr == S_OK, "Create MSAA stencil replace state: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const SampleDepthBinding binding = {dsv, replace, 0xa6};
        const UINT mask = samples == 4 ? 0x5 : 0x81;
        const UINT covered = samples == 4 ? 0x80008000 : 0x40004000;
        char shader[512];
        UINT pixels[8] = {};
        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, .25f, 0x37);
        TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                   covered, samples, mask, DXGI_FORMAT_R8G8B8A8_UNORM, td.Width, td.Height,
                   DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &binding);
        sprintf(shader, "Texture2DMS<float,%u> t;"
                "float4 main(float4 p : SV_Position) : SV_Target { float z=t.Load(int2(136,64), (uint)p.x);"
                "return abs(z-0.25)<0.00000012 ? float4(0,1,0,1) : 0; }", samples);
        TestSample(device, context, depth, shader, 0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                   samples, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0");

        // A depth-only clear must leave both stencil values intact.
        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f / 134217728.0f, 0);
        sprintf(shader, "Texture2DMS<uint4,%u> t;"
                "uint main(float4 p : SV_Position) : SV_Target { return t.Load(int2(136,64), (uint)p.x).y; }", samples);
        TestSample(device, context, stencil, shader, 0, 1, ~0u, DXGI_FORMAT_R32_UINT,
                   samples, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, NULL, NULL, pixels);
        for (UINT i = 0; i < samples; ++i)
        {
            const UINT expected = (mask & (1u << i)) ? 0xa6 : 0x37;
            ok(pixels[i] == expected, "Format %u %ux stencil sample %u: %#x expected %#x\n",
               resource, samples, i, pixels[i], expected);
        }

        sprintf(shader, "Texture2DMS<float,%u> t;"
                "uint main() : SV_Target { return asuint(t.Load(int2(136,64), %u)); }", samples, samples - 1);
        TestSample(device, context, depth, shader, unorm ? 0 : 0x32000000, 1, ~0u, DXGI_FORMAT_R32_UINT);
    }

done:
    if (replace) replace->Release();
    if (wrong) wrong->Release();
    if (stencil) stencil->Release();
    if (depth) depth->Release();
    if (dsv) dsv->Release();
    if (texture) texture->Release();
}

START_TEST(multisample_depth_stencil_planes)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT counts[] = {4, 8};
        const bool unorm_formats[] = {true, false};
        for (UINT samples : counts)
        {
            UINT color = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &color);
            ok(hr == S_OK, "RGBA8 %ux quality: %#lx\n", samples, hr);
            for (bool unorm : unorm_formats)
            {
                const DXGI_FORMAT format = unorm ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
                UINT quality = 0, z = 0, s = 0;
                hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
                ok(hr == S_OK, "Depth/stencil format %u %ux quality: %#lx\n", format, samples, hr);
                if (!color || !quality)
                {
                    skip("No matching color/depth-stencil format %u %ux\n", format, samples);
                    continue;
                }
                HRESULT z_hr = device->CheckFormatSupport(unorm ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS :
                        DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS, &z);
                HRESULT s_hr = device->CheckFormatSupport(unorm ? DXGI_FORMAT_X24_TYPELESS_G8_UINT :
                        DXGI_FORMAT_X32_TYPELESS_G8X24_UINT, &s);
                TestMultisampleDepthStencilPlanes(device, context, samples, unorm,
                        SUCCEEDED(z_hr) && SUCCEEDED(s_hr) && (z & s & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD) != 0);
            }
        }
    });
}

static void TestMultisampleDepthLoad(ID3D11Device *device, ID3D11DeviceContext *context, UINT samples)
{
    D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 1, DXGI_FORMAT_R32_TYPELESS, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
    D3D11_DEPTH_STENCIL_DESC state = {};
    ID3D11Texture2D *texture = NULL, *invalid_texture = NULL;
    ID3D11DepthStencilView *dsv = NULL, *invalid_dsv = NULL;
    ID3D11ShaderResourceView *srv = NULL, *invalid_srv = NULL;
    ID3D11UnorderedAccessView *uav = NULL;
    ID3D11DepthStencilState *write = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    ok(hr == S_OK, "Create typeless depth/SRV %ux: %#lx\n", samples, hr);
    if (FAILED(hr)) goto done;

    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    hr = device->CreateDepthStencilView(texture, &dd, &dsv);
    ok(hr == S_OK, "Create D32_FLOAT 2DMS DSV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    dd.Format = DXGI_FORMAT_R32_FLOAT;
    hr = device->CreateDepthStencilView(texture, &dd, &invalid_dsv);
    ok(FAILED(hr), "R32_FLOAT depth view unexpectedly accepted: %#lx\n", hr);

    sd.Format = DXGI_FORMAT_R32_FLOAT;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    hr = device->CreateShaderResourceView(texture, &sd, &srv);
    ok(hr == S_OK, "Create R32_FLOAT 2DMS depth SRV: %#lx\n", hr);
    if (FAILED(hr)) goto done;
    sd.Format = DXGI_FORMAT_D32_FLOAT;
    hr = device->CreateShaderResourceView(texture, &sd, &invalid_srv);
    ok(FAILED(hr), "D32_FLOAT shader view unexpectedly accepted: %#lx\n", hr);
    ud.Format = DXGI_FORMAT_R32_FLOAT;
    ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    hr = device->CreateUnorderedAccessView(texture, &ud, &uav);
    ok(FAILED(hr), "2D UAV on MSAA depth unexpectedly accepted: %#lx\n", hr);
    desc.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    hr = device->CreateTexture2D(&desc, NULL, &invalid_texture);
    ok(FAILED(hr), "MSAA depth/UAV resource unexpectedly accepted: %#lx\n", hr);

    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    state.DepthFunc = D3D11_COMPARISON_ALWAYS;
    hr = device->CreateDepthStencilState(&state, &write);
    ok(hr == S_OK, "Create MSAA depth/SRV write state: %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        const SampleDepthBinding depth = {dsv, write, 0};
        const UINT mask = samples == 4 ? 0x5 : 0x81;
        char shader[512];
        UINT pixels[8];

        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.75f, 0);
        const UINT covered = samples == 4 ? 0x80008000 : 0x40004000;
        TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                   covered, samples, mask, DXGI_FORMAT_R8G8B8A8_UNORM, desc.Width, desc.Height,
                   DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &depth);

        sprintf(shader, "Texture2DMS<float,%u> t : register(t0);"
                "float4 main(float4 p : SV_Position) : SV_Target {"
                "uint z = asuint(t.Load(int2(136,64), (uint)p.x));"
                "return z == 0u ? float4(0,1,0,1) : z == 0x3f400000u ? float4(1,0,0,1) : 0; }", samples);
        for (UINT i = 0; i < samples; ++i)
            pixels[i] = (mask & (1u << i)) ? 0xff00ff00 : 0xff0000ff;
        TestSample(device, context, srv, shader, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                samples, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                NULL, 0, NULL, 0, pixels);

        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.25f, 0);
        sprintf(shader, "Texture2DMS<float,%u> t : register(t0);"
                "float4 main() : SV_Target { uint w,h,n; t.GetDimensions(w,h,n);"
                "return (w==137 && h==65 && n==%u && asuint(t.Load(int2(136,64),%u))==0x3e800000u)"
                " ? float4(0,1,0,1) : 0; }", samples, samples, samples - 1);
        TestSample(device, context, srv, shader, 0xff00ff00);
    }

done:
    if (write) write->Release();
    if (uav) uav->Release();
    if (invalid_texture) invalid_texture->Release();
    if (invalid_srv) invalid_srv->Release();
    if (srv) srv->Release();
    if (invalid_dsv) invalid_dsv->Release();
    if (dsv) dsv->Release();
    if (texture) texture->Release();
}

START_TEST(multisample_dsv_load)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT counts[] = {4, 8};
        WCHAR enable[2];
        const bool experimental = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", enable,
            ARRAYSIZE(enable)) == 1 && enable[0] == L'1';
        UINT caps = 0;
        HRESULT hr = device->CheckFormatSupport(DXGI_FORMAT_R32_FLOAT, &caps);
        ok(hr == S_OK, "R32_FLOAT support: %#lx\n", hr);
        for (UINT samples : counts)
        {
            UINT depth = 0, typeless = 0, color = 0;
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, samples, &depth);
            ok(hr == S_OK, "D32_FLOAT %ux quality: %#lx\n", samples, hr);
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R32_TYPELESS, samples, &typeless);
            ok(hr == S_OK, "R32_TYPELESS %ux quality: %#lx\n", samples, hr);
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &color);
            ok(hr == S_OK, "RGBA8 %ux quality: %#lx\n", samples, hr);
            const bool supported = depth && typeless && color && (caps & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD);
            if (experimental)
                ok(supported, "Experimental D32 shader load requires support for %ux\n", samples);
            if (supported)
                TestMultisampleDepthLoad(device, context, samples);
            else
                skip("No D32 MSAA shader-load support for %ux\n", samples);
        }
    });
}

static void TestMultisampleD16Load(ID3D11Device *device, ID3D11DeviceContext *context,
                                  UINT samples, bool advertised)
{
    const D3D11_TEXTURE2D_DESC desc = {137, 65, 1, 1, DXGI_FORMAT_R16_TYPELESS, {samples, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    const DXGI_FORMAT stencil_aliases[] = {DXGI_FORMAT_X24_TYPELESS_G8_UINT, DXGI_FORMAT_X32_TYPELESS_G8X24_UINT};
    D3D11_DEPTH_STENCIL_VIEW_DESC dd = {};
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    D3D11_DEPTH_STENCIL_DESC state = {};
    ID3D11Texture2D *texture = NULL;
    ID3D11DepthStencilView *dsv = NULL, *stencil_dsv = NULL;
    ID3D11ShaderResourceView *srv = NULL;
    ID3D11DepthStencilState *write = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &texture);
    if (!advertised && FAILED(hr))
    {
        skip("R16_TYPELESS with both DSV and SRV binds is not supported at %ux: %#lx\n", samples, hr);
        return;
    }
    ok(hr == S_OK, "Create R16_TYPELESS depth/SRV %ux: %#lx\n", samples, hr);
    if (FAILED(hr)) goto done;

    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DMS;
    hr = device->CreateDepthStencilView(texture, &dd, &stencil_dsv);
    ok(FAILED(hr), "R16_TYPELESS %ux accepted a D24S8 view: %#lx\n", samples, hr);
    dd.Format = DXGI_FORMAT_D16_UNORM;
    hr = device->CreateDepthStencilView(texture, &dd, &dsv);
    ok(hr == S_OK, "Create D16_UNORM %ux DSV: %#lx\n", samples, hr);
    if (FAILED(hr)) goto done;

    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
    for (auto format : stencil_aliases)
    {
        ID3D11ShaderResourceView *alias = NULL;
        sd.Format = format;
        hr = device->CreateShaderResourceView(texture, &sd, &alias);
        ok(FAILED(hr), "R16_TYPELESS %ux accepted stencil SRV format %u: %#lx\n", samples, format, hr);
        if (alias) alias->Release();
    }
    sd.Format = DXGI_FORMAT_R16_UNORM;
    hr = device->CreateShaderResourceView(texture, &sd, &srv);
    ok(hr == S_OK, "Create R16_UNORM %ux SRV: %#lx\n", samples, hr);
    if (FAILED(hr)) goto done;

    state.DepthEnable = TRUE;
    state.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    state.DepthFunc = D3D11_COMPARISON_ALWAYS;
    hr = device->CreateDepthStencilState(&state, &write);
    ok(hr == S_OK, "Create D16 %ux write state: %#lx\n", samples, hr);
    if (SUCCEEDED(hr))
    {
        const SampleDepthBinding depth = {dsv, write, 0};
        const UINT mask = samples == 4 ? 0x5 : 0x81;
        const UINT covered = samples == 4 ? 0x80008000 : 0x40004000;
        char shader[512];
        UINT pixels[8];

        context->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.75f, 0);
        TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                   covered, samples, mask, DXGI_FORMAT_R8G8B8A8_UNORM, desc.Width, desc.Height,
                   DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                   D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, &depth);

        // D16 stores 49151 / 65535 here, not the exact 0.75 that D32 stores.
        sprintf(shader, "Texture2DMS<float,%u> t : register(t0);"
                "float4 main(float4 p : SV_Position) : SV_Target {"
                "float z = t.Load(int2(136,64), (uint)p.x);"
                "return z == 0 ? float4(0,1,0,1) :"
                " (z > 0.749995 && z < 0.749997) ? float4(1,0,0,1) : 0; }", samples);
        for (UINT i = 0; i < samples; ++i)
            pixels[i] = (mask & (1u << i)) ? 0xff00ff00 : 0xff0000ff;
        TestSample(device, context, srv, shader, 0, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                   samples, 1, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                   NULL, 0, NULL, 0, pixels);
    }

done:
    if (write) write->Release();
    if (srv) srv->Release();
    if (stencil_dsv) stencil_dsv->Release();
    if (dsv) dsv->Release();
    if (texture) texture->Release();
}

START_TEST(multisample_d16_load)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT counts[] = {4, 8};
        UINT caps = 0;
        HRESULT hr = device->CheckFormatSupport(DXGI_FORMAT_R16_UNORM, &caps);
        ok(hr == S_OK, "R16_UNORM support: %#lx\n", hr);
        for (UINT samples : counts)
        {
            UINT depth = 0, typeless = 0, color = 0;
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_D16_UNORM, samples, &depth);
            ok(hr == S_OK, "D16_UNORM %ux quality: %#lx\n", samples, hr);
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R16_TYPELESS, samples, &typeless);
            ok(hr == S_OK, "R16_TYPELESS %ux quality: %#lx\n", samples, hr);
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &color);
            ok(hr == S_OK, "RGBA8 %ux quality: %#lx\n", samples, hr);
            if (depth && color)
                TestMultisampleD16Load(device, context, samples,
                                      typeless && (caps & D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD));
            else
                skip("No matching D16/RGBA8 %ux support\n", samples);
        }
    });
}

START_TEST(multisample_packed_color)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R11G11B10_FLOAT,
            DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT,
            DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32_FLOAT,
            DXGI_FORMAT_R32G32B32A32_FLOAT,
            DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16_FLOAT};
        const UINT sample_counts[] = {4, 8};
        WCHAR opt_in[2];
        const bool experimental = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA", opt_in,
            ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
        for (auto format : formats)
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
            ok(hr == S_OK, "Packed MSAA quality format %u, %u samples: %#lx\n", format, samples, hr);
            if (experimental && format == DXGI_FORMAT_R32G32B32A32_FLOAT && samples == 8)
            {
                ok(!quality, "Experimental RGBA32_FLOAT must not advertise 8x\n");
                continue;
            }
            if (experimental) ok(quality, "Experimental packed MSAA format %u requires %u samples\n", format, samples);
            if (!quality)
            {
                skip("No %u-sample packed color for format %u\n", samples, format);
                continue;
            }
            const UINT64 expected = MsaaPackedRed(format, samples);
            const UINT64 expected_high = format == DXGI_FORMAT_R32G32B32A32_FLOAT ? expected << 32 : 0;
            const UINT mask = 1u << (samples - 1);
            ID3D11Texture2D *texture = NULL;
            TestSample(device, context, NULL, "float4 main() : SV_Target {return float4(1,0,0,1);}",
                       expected, samples, mask, format, 137, 65, DXGI_FORMAT_UNKNOWN, 0, &texture,
                       "ps_4_0", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL, NULL, 0, 0,
                       NULL, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, NULL, NULL, NULL, expected_high);
            if (texture)
            {
                ID3D11ShaderResourceView *view = NULL;
                hr = device->CreateShaderResourceView(texture, NULL, &view);
                ok(hr == S_OK && view, "Packed MSAA shader view format %u: %#lx\n", format, hr);
                if (view)
                {
                    char shader[256];
                    for (UINT i = 0; i < samples; ++i)
                    {
                        sprintf(shader, "Texture2DMS<float4,%u> t : register(t0);"
                                        "float4 main() : SV_Target {return float4(t.Load(int2(136,64), %u).r,0,0,1);}",
                                        samples, i);
                        TestSample(device, context, view, shader, i == samples - 1 ? 0xff0000ff : 0xff000000);
                    }
                    view->Release();
                }
                texture->Release();
            }
            TestMultisampleRtvCopy(device, context, format, samples);
        }
    });
}

static void CheckTypedSrgbResolve(ID3D11Device *device, ID3D11DeviceContext *context,
                                  ID3D11Texture2D *source, DXGI_FORMAT format)
{
    D3D11_TEXTURE2D_DESC desc;
    source->GetDesc(&desc);
    desc.SampleDesc = {1, 0};
    desc.BindFlags = 0;
    ID3D11Texture2D *resolved = NULL, *staging = NULL;
    HRESULT hr = device->CreateTexture2D(&desc, NULL, &resolved);
    ok(hr == S_OK && resolved, "Typed sRGB resolve destination %u: %#lx\n", format, hr);
    if (!resolved) return;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device->CreateTexture2D(&desc, NULL, &staging);
    ok(hr == S_OK && staging, "Typed sRGB resolve readback %u: %#lx\n", format, hr);
    if (staging)
    {
        context->ResolveSubresource(resolved, 0, source, 0, format);
        context->CopyResource(staging, resolved);
        D3D11_MAPPED_SUBRESOURCE map;
        hr = context->Map(staging, 0, D3D11_MAP_READ, 0, &map);
        ok(hr == S_OK, "Map typed sRGB resolve %u: %#lx\n", format, hr);
        if (SUCCEEDED(hr))
        {
            const UINT expected = format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? 0x40896300 : 0x40006389;
            UINT incorrect = 0;
            for (UINT y = 0; y < desc.Height; ++y)
            {
                const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
                for (UINT x = 0; x < desc.Width; ++x)
                    incorrect += !MatchesUnormPixel(row[x], expected);
            }
            ok(!incorrect, "Typed linear-space resolve %u: %u incorrect pixels (first %#x, expected %#x)\n",
               format, incorrect, *static_cast<const UINT *>(map.pData), expected);
            context->Unmap(staging, 0);
        }
        staging->Release();
    }
    resolved->Release();
}

START_TEST(multisample_typed_color)
{
    WCHAR opt_in[2];
    const bool required = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA_COLOR_FORMAT_TEST", opt_in,
        ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
    const bool integer_required = GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_MSAA_INTEGER_FORMAT_TEST", opt_in,
        ARRAYSIZE(opt_in)) == 1 && opt_in[0] == L'1';
    bool ran = false;
    RunFeatureLevel11Test([&](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        static const struct
        {
            DXGI_FORMAT format;
            const char *type, *value, *check;
            bool srgb;
            FLOAT clear[4];
            const char *clear_check;
        } cases[] = {
            {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, "float4", "float4(.5,.25,0,.5)",
             "all(abs(v-float4(.5,.25,0,.5)) < .005)", true, {}, "all(v==0)"},
            {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, "float4", "float4(.5,.25,0,.5)",
             "all(abs(v-float4(.5,.25,0,.5)) < .005)", true, {}, "all(v==0)"},
            {DXGI_FORMAT_R8G8B8A8_UINT, "uint4", "uint4(249,129,17,231)",
             "all(v==uint4(249,129,17,231))", false, {-3.5f, 17.5f, 300.0f, 42.75f},
             "all(v==uint4(0,18,255,43))"},
            {DXGI_FORMAT_R8G8B8A8_SINT, "int4", "int4(-127,73,-19,116)",
             "all(v==int4(-127,73,-19,116))", false, {-300.0f, -18.5f, 126.75f, 3.5f},
             "all(v==int4(-128,-18,127,4))"},
        };
        HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
        auto compile = compiler ? reinterpret_cast<decltype(&D3DCompile)>(
                GetProcAddress(compiler, "D3DCompile")) : NULL;
        if (!compile)
        {
            if (required || integer_required) ok(false, "Typed MSAA qualification requires D3DCompile\n");
            else skip("Shader compiler unavailable\n");
            if (compiler) FreeLibrary(compiler);
            return;
        }
        ran = true;
        for (const auto &test : cases)
        for (UINT samples = 4; samples <= 8; samples *= 2)
        {
            const DXGI_FORMAT format = test.format;
            UINT support = 0, quality = 0;
            HRESULT hr = device->CheckFormatSupport(format, &support);
            ok(hr == S_OK, "Typed MSAA format support %u: %#lx\n", format, hr);
            hr = device->CheckMultisampleQualityLevels(format, samples, &quality);
            ok(hr == S_OK, "Typed MSAA quality %u (%ux): %#lx\n", format, samples, hr);
            const UINT rt_load = D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET | D3D11_FORMAT_SUPPORT_MULTISAMPLE_LOAD;
            const bool resolve = (support & D3D11_FORMAT_SUPPORT_MULTISAMPLE_RESOLVE) != 0;
            if (required && format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB && (test.srgb || !integer_required))
            {
                ok(!quality && !(support & rt_load) && !resolve,
                   "Unqualified typed MSAA format %u exposed (%ux): support %#x, quality %u\n",
                   format, samples, support, quality);
                const D3D11_TEXTURE2D_DESC desc = {16, 16, 1, 1, format, {samples, 0},
                    D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
                ID3D11Texture2D *texture = NULL;
                hr = device->CreateTexture2D(&desc, NULL, &texture);
                ok(FAILED(hr) && !texture, "Unqualified typed MSAA texture %u (%ux): %#lx\n", format, samples, hr);
                if (texture) texture->Release();
                continue;
            }
            if (!test.srgb) ok(!resolve, "Integer format %u must not advertise resolve\n", format);
            if (required || (!test.srgb && integer_required) || quality)
            {
                ok(quality != 0 && (support & rt_load) == rt_load,
                   "Missing typed MSAA render/load for %u (%ux), support %#x\n", format, samples, support);
                ok(resolve == test.srgb, "Unexpected typed MSAA resolve support for format %u: %#x\n", format, support);
            }
            if (!quality)
            {
                skip("Typed MSAA format %u (%ux) not advertised\n", format, samples);
                continue;
            }

            const UINT width = 137, height = 65, mask = 0x55;
            const D3D11_TEXTURE2D_DESC desc = {width, height, 1, 1, format,
                {samples, D3D11_STANDARD_MULTISAMPLE_PATTERN}, D3D11_USAGE_DEFAULT,
                D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
            ID3D11Texture2D *textures[2] = {};
            ID3D11RenderTargetView *targets[2] = {};
            ID3D11ShaderResourceView *views[2] = {};
            for (UINT i = 0; i < ARRAYSIZE(textures); ++i)
            {
                hr = device->CreateTexture2D(&desc, NULL, &textures[i]);
                ok(hr == S_OK && textures[i], "Typed MSAA texture %u format %u (%ux): %#lx\n", i, format, samples, hr);
                if (!textures[i]) break;
                hr = device->CreateRenderTargetView(textures[i], NULL, &targets[i]);
                ok(hr == S_OK && targets[i], "Typed MSAA RTV %u: %#lx\n", i, hr);
                hr = device->CreateShaderResourceView(textures[i], NULL, &views[i]);
                ok(hr == S_OK && views[i], "Typed MSAA SRV %u: %#lx\n", i, hr);
            }
            if (!test.srgb && integer_required && textures[0])
            {
                const DXGI_FORMAT other = format == DXGI_FORMAT_R8G8B8A8_UINT
                    ? DXGI_FORMAT_R8G8B8A8_SINT : DXGI_FORMAT_R8G8B8A8_UINT;
                const D3D11_RENDER_TARGET_VIEW_DESC rd = {other, D3D11_RTV_DIMENSION_TEXTURE2DMS, {}};
                const D3D11_SHADER_RESOURCE_VIEW_DESC sd = {other, D3D11_SRV_DIMENSION_TEXTURE2DMS, {}};
                ID3D11RenderTargetView *wrong_rtv = NULL;
                ID3D11ShaderResourceView *wrong_srv = NULL;
                hr = device->CreateRenderTargetView(textures[0], &rd, &wrong_rtv);
                ok(FAILED(hr) && !wrong_rtv, "Reinterpreted integer MSAA RTV %u (%ux): %#lx\n", format, samples, hr);
                hr = device->CreateShaderResourceView(textures[0], &sd, &wrong_srv);
                ok(FAILED(hr) && !wrong_srv, "Reinterpreted integer MSAA SRV %u (%ux): %#lx\n", format, samples, hr);
                if (wrong_rtv) wrong_rtv->Release();
                if (wrong_srv) wrong_srv->Release();

                D3D11_TEXTURE2D_DESC unsupported = desc;
                unsupported.SampleDesc.Quality = 0;
                for (UINT variant = 0; variant < 3; ++variant)
                {
                    D3D11_TEXTURE2D_DESC invalid = unsupported;
                    if (variant == 0) invalid.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
                    if (variant == 1) invalid.ArraySize = 2;
                    if (variant == 2) invalid.SampleDesc.Quality = D3D11_CENTER_MULTISAMPLE_PATTERN;
                    ID3D11Texture2D *texture = NULL;
                    hr = device->CreateTexture2D(&invalid, NULL, &texture);
                    ok(FAILED(hr) && !texture, "Unsupported integer MSAA resource %u variant %u (%ux): %#lx\n",
                       format, variant, samples, hr);
                    if (texture) texture->Release();
                }
            }

            ID3D11VertexShader *vs = NULL;
            ID3D11PixelShader *ps = NULL;
            char shader[512];
            sprintf(shader, "%s main() : SV_Target {return %s;}", test.type, test.value);
            ID3DBlob *vs_code = CompileTestShader(compile, fullscreen_vs, "vs_4_0");
            ID3DBlob *ps_code = CompileTestShader(compile, shader, "ps_4_0");
            if (vs_code)
            {
                hr = device->CreateVertexShader(vs_code->GetBufferPointer(), vs_code->GetBufferSize(), NULL, &vs);
                ok(hr == S_OK && vs, "Typed MSAA vertex shader: %#lx\n", hr);
                vs_code->Release();
            }
            if (ps_code)
            {
                hr = device->CreatePixelShader(ps_code->GetBufferPointer(), ps_code->GetBufferSize(), NULL, &ps);
                ok(hr == S_OK && ps, "Typed MSAA pixel shader format %u: %#lx\n", format, hr);
                ps_code->Release();
            }
            if (targets[0] && targets[1] && views[0] && views[1] && vs && ps)
            {
                const FLOAT zero[4] = {};
                const D3D11_VIEWPORT viewport = {0, 0, width, height, 0, 1};
                context->ClearRenderTargetView(targets[0], test.clear);
                context->ClearRenderTargetView(targets[1], zero);
                context->VSSetShader(vs, NULL, 0);
                context->PSSetShader(ps, NULL, 0);
                context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                context->RSSetViewports(1, &viewport);
                context->OMSetRenderTargets(1, &targets[0], NULL);
                context->OMSetBlendState(NULL, NULL, mask);
                context->Draw(3, 0);
                context->ClearState();

                if (test.srgb && resolve)
                    CheckTypedSrgbResolve(device, context, textures[0], format);
                for (UINT i = 0; i < ARRAYSIZE(views); ++i)
                {
                    if (i == 1)
                    {
                        context->CopyResource(textures[1], textures[0]);
                        context->ClearRenderTargetView(targets[0], zero);
                    }
                    for (UINT sample = 0; sample < samples; ++sample)
                    {
                        sprintf(shader, "Texture2DMS<%s,%u> t : register(t0);"
                                "float4 main(float4 p : SV_Position) : SV_Target {"
                                "%s v=t.Load(int2(p.xy), %u); return %s ? float4(0,1,0,1) : float4(1,0,0,1);}",
                                test.type, samples, test.type, sample, (mask & (1u << sample)) ? test.check : test.clear_check);
                        trace("Typed MSAA format %u (%ux) %s sample %u\n", format, samples,
                              i ? "copied" : "rendered", sample);
                        TestSample(device, context, views[i], shader, 0xff00ff00, 1, ~0u,
                                   DXGI_FORMAT_R8G8B8A8_UNORM, width, height);
                    }
                }
            }
            if (ps) ps->Release();
            if (vs) vs->Release();
            for (auto view : views) if (view) view->Release();
            for (auto target : targets) if (target) target->Release();
            for (auto texture : textures) if (texture) texture->Release();
        }
        FreeLibrary(compiler);
    });
    if (required || integer_required) ok(ran, "Typed MSAA qualification did not reach a D3D11 hardware device and compiler\n");
}

START_TEST(multisample_dsv_copy)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        RunMultisampleDepthTargets(device, context, MultisampleDepthCase::Copy);
    });
}

START_TEST(multisample_center)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT sample_counts[] = {4, 8};
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality);
            ok(hr == S_OK, "MSAA center quality at %u samples: %#lx\n", samples, hr);
            if (!quality) { skip("No center-pattern candidate at %u samples\n", samples); continue; }
            TestMultisamplePositions(device, context, DXGI_FORMAT_R8G8B8A8_UNORM, samples, true);
            const DWORD rasterizer_position[] = {
                0x43425844, 0, 0, 0, 0, 1, 0xa0, 1, 36, 0x58454853, 0x74, 0x50, 29,
                0x02000068, 1, 0x03000065, 0x001020f2, 0,
                0x0600006e, 0x00100032, 0, 0x0000e046, 0x00004001, 1, // sample_pos rasterizer
                0x07000000, 0x00102032, 0, 0x00100e46, 0, 0x00004001, 0x3f000000,
                0x08000036, 0x001020c2, 0, 0x00004002, 0, 0, 0, 0x3f800000,
                0x0100003e,
            };
            TestSample(device, context, NULL, NULL, 0xff008080, samples, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 137, 65,
                       DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                       rasterizer_position, sizeof(rasterizer_position), NULL, 0, NULL, NULL, 0, 0,
                       NULL, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                       3, NULL, NULL, NULL, NULL, 0, D3D11_CENTER_MULTISAMPLE_PATTERN);

            constexpr UINT width = 137, height = 65;
            const SampleVertexBindings vertices = {
                "float4 main(uint id : SV_VertexID) : SV_Position {"
                "return float4(id == 1 ? 0.75 : -0.75, id == 2 ? -0.75 : 0.75, 0, 1);}",
                NULL, NULL, NULL, NULL,
            };
            UINT pixels[width * height];
            const UINT patterns[] = {D3D11_STANDARD_MULTISAMPLE_PATTERN, D3D11_CENTER_MULTISAMPLE_PATTERN};
            for (UINT pattern : patterns)
            {
                memset(pixels, 0xff, sizeof(pixels));
                TestSample(device, context, NULL, "float4 main() : SV_Target { return float4(0,1,0,1); }",
                           0, samples, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, width, height, DXGI_FORMAT_UNKNOWN,
                           0, NULL, "ps_4_0", D3D11_COMPARISON_NEVER, NULL, 0, NULL, 0, NULL,
                           NULL, 0, 0, &vertices, NULL, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
                           3, NULL, NULL, NULL, pixels, 0, pattern);
                UINT full = 0, empty = 0;
                for (UINT pixel : pixels)
                {
                    full += pixel == 0xff00ff00;
                    empty += pixel == 0;
                }
                const UINT partial = ARRAYSIZE(pixels) - full - empty;
                const bool center = pattern == D3D11_CENTER_MULTISAMPLE_PATTERN;
                ok(full && empty && (center ? !partial : !!partial),
                   "%u samples, %s pattern: %u full, %u empty, %u partial pixels\n",
                   samples, center ? "center" : "standard", full, empty, partial);
            }
        }
    });
}

START_TEST(multisample_predicated_resolve)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT rates[] = {4, 8};
        for (UINT samples : rates)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality);
            ok(hr == S_OK, "MSAA predicated resolve quality %u: %#lx\n", samples, hr);
            if (quality) TestMultisampleRtvCopy(device, context, DXGI_FORMAT_R8G8B8A8_UNORM, samples, true);
            else skip("No RGBA8 at %u samples\n", samples);
        }
    });
}

START_TEST(multisample_frequency)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT sample_counts[] = {4, 8};
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality);
            ok(hr == S_OK, "Sample-frequency quality at %u samples: %#lx\n", samples, hr);
            if (!quality)
            {
                skip("No sample-frequency target at %u samples\n", samples);
                continue;
            }
            char index[192], count[192];
            sprintf(index, "float4 main(uint i : SV_SampleIndex) : SV_Target {"
                           "return i == %u ? float4(0,1,0,1) : 0; }", samples - 1);
            sprintf(count, "float4 main() : SV_Target { return GetRenderTargetSampleCount() == %u"
                           " ? float4(0,1,0,1) : float4(1,0,0,1); }", samples);
            const UINT one = samples == 4 ? 0x40004000 : 0x20002000;
            TestSample(device, context, NULL, index, one, samples, ~0u,
                       DXGI_FORMAT_R8G8B8A8_UNORM, 137, 65, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
            TestSample(device, context, NULL, index, 0, samples, (1u << (samples - 1)) - 1,
                       DXGI_FORMAT_R8G8B8A8_UNORM, 137, 65, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
            TestSample(device, context, NULL, count, 0xff00ff00, samples, ~0u,
                       DXGI_FORMAT_R8G8B8A8_UNORM, 137, 65, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_4_1");
        }
    });
}

START_TEST(multisample_coverage)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        D3D11_BLEND_DESC desc = {};
        desc.AlphaToCoverageEnable = TRUE;
        desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11BlendState *blend = NULL;
        HRESULT hr = device->CreateBlendState(&desc, &blend);
        ok(hr == S_OK && blend, "Create MSAA alpha-to-coverage state: %#lx\n", hr);
        if (!blend) return;
        const UINT sample_counts[] = {4, 8};
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality);
            ok(hr == S_OK, "MSAA coverage quality at %u samples: %#lx\n", samples, hr);
            if (!quality)
            {
                skip("No MSAA coverage target at %u samples\n", samples);
                continue;
            }
            const auto draw = [&](const char *shader, UINT expected, UINT mask, ID3D11BlendState *state)
            {
                TestSample(device, context, NULL, shader, expected, samples, mask, DXGI_FORMAT_R8G8B8A8_UNORM,
                           137, 65, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                           NULL, 0, NULL, 0, NULL, NULL, 0, 0, NULL, NULL,
                           D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, NULL, state);
            };
            const UINT one = samples == 4 ? 0x40004000 : 0x20002000;
            draw("float4 main() : SV_Target { return float4(0,1,0,0); }", 0, ~0u, blend);
            draw("float4 main() : SV_Target { return float4(0,1,0,1); }", 0xff00ff00, ~0u, blend);
            draw("float4 main() : SV_Target { return float4(0,1,0,1); }", one, 1u << (samples - 1), blend);
            constexpr const char *coverage =
                "float4 main(out uint m : SV_Coverage) : SV_Target { m = 2; return float4(0,1,0,1); }";
            draw(coverage, one, ~0u, NULL);
            draw(coverage, 0, 1, NULL);
            draw("float4 main(out uint m : SV_Coverage) : SV_Target { m = 2; return float4(0,1,0,0); }",
                 samples == 4 ? 0x00004000 : 0x00002000, ~0u, blend);
        }
        blend->Release();
    });
}

START_TEST(multisample_input_coverage)
{
    RunFeatureLevel11Test([](ID3D11Device *device, ID3D11DeviceContext *context)
    {
        const UINT sample_counts[] = {4, 8};
        for (UINT samples : sample_counts)
        {
            UINT quality = 0;
            HRESULT hr = device->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, samples, &quality);
            ok(hr == S_OK, "MSAA input coverage quality at %u samples: %#lx\n", samples, hr);
            if (!quality)
            {
                skip("No MSAA input coverage target at %u samples\n", samples);
                continue;
            }
            const DWORD input[] = {
                0x43425844, 0, 0, 0, 0, 1, 0xa8, 1, 36, 0x58454853, 0x7c, 0x00000050, 31,
                0x02000862, 0x00023012, // dcl_input_ps vCoverage.x
                0x03000065, 0x001020f2, 0,
                0x02000068, 1,
                0x06000020, 0x00100012, 0, 0x0002300a, 0x00004001, (1u << samples) - 1,
                0x0f000037, 0x001020f2, 0, 0x0010000a, 0,
                0x00004002, 0, 0x3f800000, 0, 0x3f800000,
                0x00004002, 0x3f800000, 0, 0, 0x3f800000,
                0x0100003e,
            };
            // A clipped triangle can produce separate PS invocations for its subtriangles.
            const SampleVertexBindings vertices = {
                "float4 main(uint id : SV_VertexID) : SV_Position {"
                "return float4(id == 1 ? 0.75 : -0.75, id == 2 ? -0.75 : 0.75, 0, 1);}",
                NULL, NULL, NULL, NULL,
            };
            constexpr UINT width = 137, height = 65;
            UINT raster[width * height], coverage[width * height];
            memset(raster, 0xff, sizeof(raster));
            memset(coverage, 0xff, sizeof(coverage));
            char shader[256];
            // Encode sample-frequency writes as two bitfields after resolve.
            sprintf(shader, "float4 main(uint i : SV_SampleIndex) : SV_Target {"
                            "float v=(1u << (i & 3)) * (%u.0 / 255.0);"
                            "return i < 4 ? float4(v,0,0,1) : float4(0,v,0,1); }", samples);
            const auto draw = [&](const char *source, const DWORD *code, SIZE_T size, UINT *output)
            {
                TestSample(device, context, NULL, source, 0, samples, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM,
                           width, height, DXGI_FORMAT_UNKNOWN, 0, NULL, "ps_5_0", D3D11_COMPARISON_NEVER,
                           code, size, NULL, 0, NULL, NULL, 0, 0, &vertices, NULL,
                           D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST, 3, NULL, NULL, NULL, output);
            };
            draw(shader, NULL, 0, raster);
            draw(NULL, input, sizeof(input), coverage);

            UINT full = 0, partial = 0, bad = 0, first = 0;
            for (UINT i = 0; i < ARRAYSIZE(raster); ++i)
            {
                UINT mask = (raster[i] & 255u) | (((raster[i] >> 8) & 255u) << 4);
                const UINT all = (1u << samples) - 1;
                UINT covered = 0;
                for (UINT bits = mask; bits; bits &= bits - 1) ++covered;
                full += mask == all;
                partial += mask != all && mask && !(mask & ~all);
                const UINT intensity = (covered * 255 + samples / 2) / samples;
                const UINT expected = (intensity << 24) | (intensity << (mask == all ? 8 : 0));
                if ((mask & ~all) || !MatchesUnormPixel(coverage[i], expected))
                {
                    if (!bad) first = i;
                    ++bad;
                }
            }
            ok(full && partial && full + partial < ARRAYSIZE(raster),
               "%u samples: expected fully covered, partially covered and empty pixels; got %u full, %u partial\n",
               samples, full, partial);
            ok(!bad, "%u samples: %u disagreements (%u full, %u partial); first (%u,%u), raster %#x coverage %#x\n",
               samples, bad, full, partial, first % width, first / width, raster[first], coverage[first]);
        }
    });
}

START_TEST(raster_coverage)
{
    typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE,
            UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HMODULE runtime = LoadLibraryW(L"d3d11.dll");
    CREATE_DEVICE create = runtime ? reinterpret_cast<CREATE_DEVICE>(GetProcAddress(runtime, "D3D11CreateDevice")) : NULL;
    if (!create) { skip("D3D11 unavailable\n"); return; }
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    HRESULT hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
    if (FAILED(hr)) { skip("Hardware D3D11 unavailable: %#lx\n", hr); FreeLibrary(runtime); return; }
    const DXGI_FORMAT formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM};
    for (UINT i = 0; i < ARRAYSIZE(formats); ++i)
    {
        TestSample(device, context, NULL, "float4 main(float4 p : SV_Position) : SV_Target { return float4(0,1,0,1); }",
                0xff00ff00, 1, ~0u, formats[i], 992, 509);
    }
    const DXGI_FORMAT vertex_formats[] = {DXGI_FORMAT_R8G8B8A8_UNORM,
        DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT};
    /* Exercise vertex attributes after the vertex/instance ID prefix, and
     * an attributes-only shader with a sparse, noperspective color varying.
     */
    for (UINT mode = 0; mode < 3; ++mode)
        for (UINT i = 0; i < ARRAYSIZE(vertex_formats); ++i)
        {
            trace("Color vertex format %u, mode %u\n", vertex_formats[i], mode);
            const char *ps = mode == 2
                    ? "float4 main(float4 p : SV_Position, float4 extra : TEXCOORD, noperspective float4 color : COLOR) : SV_Target { return color; }"
                    : "float4 main(float4 p : SV_Position, float4 color : COLOR) : SV_Target { return color; }";
            TestSample(device, context, NULL, ps,
                    0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 992, 509, vertex_formats[i], mode);
        }
    TestSample(device, context, NULL,
            "float4 main(float4 p : SV_Position, float4 color : COLOR) : SV_Target { return color; }",
            0xff00ff00, 1, ~0u, DXGI_FORMAT_R8G8B8A8_UNORM, 64, 32, DXGI_FORMAT_UNKNOWN, 3);
    context->ClearState();
    context->Flush();
    context->Release();
    device->Release();
    FreeLibrary(runtime);
}


START_TEST(null_texture)
{
    typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE,
            UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HMODULE runtime = LoadLibraryW(L"d3d11.dll");
    CREATE_DEVICE create = runtime ? reinterpret_cast<CREATE_DEVICE>(GetProcAddress(runtime, "D3D11CreateDevice")) : NULL;
    if (!create) { skip("D3D11 unavailable\n"); return; }
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    HRESULT hr = create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context);
    if (FAILED(hr)) { skip("Hardware D3D11 unavailable: %#lx\n", hr); FreeLibrary(runtime); return; }

    const char *sources[] = {
        "Texture2D<float4> t : register(t0); SamplerState s : register(s0); float4 main() : SV_Target {return t.SampleLevel(s,float2(0.5,0.5),0);}",
        "Texture2D<float4> t : register(t0); float4 main() : SV_Target {return t.Load(int3(0,0,0));}",
        "Texture2D<float4> t : register(t0); float4 main() : SV_Target {uint w,h,l; t.GetDimensions(0,w,h,l); return float4(w,h,l,0);}",
        "Texture2D<float4> t : register(t0); float4 main() : SV_Target {uint w,h,l; t.GetDimensions(3,w,h,l); return float4(w,h,l,0);}",
        "Texture3D<float4> t : register(t0); float4 main() : SV_Target {return t.Load(int4(0,0,0,0));}",
        "Texture3D<float4> t : register(t0); float4 main() : SV_Target {uint w,h,d,l; t.GetDimensions(0,w,h,d,l); return float4(w,h,d,l);}",
        "Texture2DArray<float4> t : register(t0); float4 main() : SV_Target {uint w,h,a,l; t.GetDimensions(0,w,h,a,l); return float4(w,h,a,l);}",
        "TextureCube<float4> t : register(t0); SamplerState s : register(s0); float4 main() : SV_Target {return t.SampleLevel(s,float3(1,0,0),0);}"
    };
    for (UINT i = 0; i < ARRAYSIZE(sources); ++i)
    {
        trace("Unbound texture case %u\n", i);
        /* Windows 11 reads the same dimensions of an unbound view through this host. */
        if (DeviceIsVirtio3d(device) && (i == 2 || i == 3 || i == 5 || i == 6)) continue;
        TestSample(device, context, NULL, sources[i], 0);
    }

    /* A bound view must retain its contents after unbound-view variants. */
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const UINT green = 0xff00ff00;
    D3D11_SUBRESOURCE_DATA initial = {};
    initial.pSysMem = &green; initial.SysMemPitch = sizeof(green);
    ID3D11Texture2D *texture = NULL;
    ID3D11ShaderResourceView *view = NULL;
    hr = device->CreateTexture2D(&desc, &initial, &texture);
    ok(hr == S_OK, "Bound control texture: %#lx\n", hr);
    if (texture) hr = device->CreateShaderResourceView(texture, NULL, &view);
    ok(hr == S_OK && view, "Bound control view: %#lx\n", hr);
    if (view)
    {
        TestSample(device, context, view, sources[0], green);
        TestSample(device, context, view, sources[2], 0x00ffffff);
        TestSample(device, context, view, sources[3], 0x00ff0000);
        TestSample(device, context, NULL, sources[0], 0);
        TestSample(device, context, view, sources[0], green);
        view->Release();
    }
    if (texture) texture->Release();
    context->ClearState();
    context->Flush();
    context->Release();
    device->Release();
    FreeLibrary(runtime);
}
