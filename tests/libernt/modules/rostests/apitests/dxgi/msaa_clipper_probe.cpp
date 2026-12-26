/*
 * PROJECT:     LiberNT DXGI tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Standalone Windows 11 / LiberNT D3D11 MSAA comparison
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 *
 * Build in a Windows SDK developer command prompt:
 * cl /nologo /EHsc /W4 msaa_clipper_probe.cpp d3d11.lib
 * Capture stdout as CSV. Use --interp-only, --eval-only, --centroid-only
 * or --coverage-only to run one probe. Coverage is limited to 4x;
 * eval also supports --center.
 */

#include <d3d11.h>
#include <wrl/client.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "msaa_clipper_dxbc.h"

using Microsoft::WRL::ComPtr;

static constexpr unsigned extent = 8, coverageSamples = 4;
static constexpr DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;

static void check(HRESULT hr, const char *what)
{
    if (FAILED(hr))
    {
        fprintf(stderr, "%s failed: 0x%08lx\n", what, static_cast<unsigned long>(hr));
        exit(2);
    }
}

struct Vertex { float x, y, z; };
static const Vertex full[] = {{-1, -1, .5f}, {3, -1, .5f}, {-1, 3, .5f}};
static const Vertex evalFull[] = {{-1, -1, 1}, {3, -1, 2}, {-1, 3, 4}};
// Vertical edge crosses pixel 4 just beyond its center (screen X = 4 + 9/16).
static const Vertex centroidTriangle[] = {{.140625f, -1, .5f}, {1, 0, .5f}, {.140625f, 1, .5f}};
static const Vertex control[] = {{-.875f, -.875f, .5f}, {.875f, -.875f, .5f}, {-.125f, .875f, .5f}};
static const Vertex clipped[] = {control[0], control[1], {-.125f, .875f, -.5f}};
static const Vertex manual[] = {
    control[0], control[1], {.375f, 0, 0}, control[0], {.375f, 0, 0}, {-.5f, 0, 0},
};

struct Pixels { unsigned char rgba[extent][extent][4]; };
struct Probe
{
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11RenderTargetView> msRtv, readRtv;
    ComPtr<ID3D11ShaderResourceView> msSrv;
    ComPtr<ID3D11Texture2D> readTexture, staging;
    ComPtr<ID3D11VertexShader> geometryVs, readVs;
    ComPtr<ID3D11PixelShader> readPs;
    ComPtr<ID3D11Buffer> vb, params;
    ComPtr<ID3D11BlendState> add;

    explicit Probe(bool warp, bool histogram, unsigned samples, bool eval, bool center)
    {
        const auto driver = warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr, driver, nullptr, 0, &level, 1, D3D11_SDK_VERSION,
                                &dev, nullptr, &ctx), "D3D11CreateDevice");
        fprintf(stderr, "D3D11 FL11_0 driver=%s, %ux %s pattern, RGBA8\n",
                warp ? "WARP" : "hardware", samples, center ? "center" : "standard");
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = extent;
        td.MipLevels = td.ArraySize = 1;
        td.Format = format;
        td.SampleDesc = {samples, center ? D3D11_CENTER_MULTISAMPLE_PATTERN : D3D11_STANDARD_MULTISAMPLE_PATTERN};
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> ms;
        check(dev->CreateTexture2D(&td, nullptr, &ms), "CreateTexture2D (MSAA pattern)");
        check(dev->CreateRenderTargetView(ms.Get(), nullptr, &msRtv), "CreateRenderTargetView (MSAA)");
        check(dev->CreateShaderResourceView(ms.Get(), nullptr, &msSrv), "CreateShaderResourceView (MSAA)");
        td.SampleDesc = {1, 0};
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        check(dev->CreateTexture2D(&td, nullptr, &readTexture), "CreateTexture2D (sample extract)");
        check(dev->CreateRenderTargetView(readTexture.Get(), nullptr, &readRtv), "CreateRenderTargetView (sample extract)");
        td.BindFlags = 0;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(dev->CreateTexture2D(&td, nullptr, &staging), "CreateTexture2D (staging)");

        D3D11_BLEND_DESC blend = {};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.DestBlend = rt.SrcBlendAlpha = rt.DestBlendAlpha = D3D11_BLEND_ONE;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (histogram)
            check(dev->CreateBlendState(&blend, &add), "CreateBlendState (one count per write)");
        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = raster.MultisampleEnable = TRUE;
        ComPtr<ID3D11RasterizerState> rs;
        check(dev->CreateRasterizerState(&raster, &rs), "CreateRasterizerState");
        ctx->RSSetState(rs.Get());
        D3D11_VIEWPORT vp = {0, 0, extent, extent, 0, 1};
        ctx->RSSetViewports(1, &vp);

        D3D11_BUFFER_DESC bd = {};
        bd.ByteWidth = sizeof(manual);
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        check(dev->CreateBuffer(&bd, nullptr, &vb), "CreateBuffer (vertices)");
        bd.ByteWidth = 16;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        check(dev->CreateBuffer(&bd, nullptr, &params), "CreateBuffer (parameters)");
        ID3D11Buffer *c = params.Get();
        ctx->PSSetConstantBuffers(0, 1, &c);
        ID3D11Buffer *v = vb.Get();
        const UINT stride = sizeof(Vertex), offset = 0;
        ctx->IASetVertexBuffers(0, 1, &v, &stride, &offset);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        check(dev->CreateVertexShader(vertexDxbc, sizeof(vertexDxbc), nullptr, &readVs),
              "CreateVertexShader");
        geometryVs = readVs;
        if (eval)
            check(dev->CreateVertexShader(evalVertexDxbc, sizeof(evalVertexDxbc), nullptr,
                                          geometryVs.ReleaseAndGetAddressOf()), "CreateVertexShader (varying W)");
        D3D11_INPUT_ELEMENT_DESC input = {
            "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0,
        };
        ComPtr<ID3D11InputLayout> layout;
        check(dev->CreateInputLayout(&input, 1, vertexDxbc, sizeof(vertexDxbc), &layout),
              "CreateInputLayout");
        ctx->IASetInputLayout(layout.Get());
        readPs = samples == 8 ? pixelShader("readback 8x", readback8Dxbc, sizeof(readback8Dxbc))
                              : pixelShader("readback 4x", readbackDxbc, sizeof(readbackDxbc));
    }

    ComPtr<ID3D11PixelShader> pixelShader(const char *entry, const uint32_t *code, size_t bytes)
    {
        ComPtr<ID3D11PixelShader> ps;
        check(dev->CreatePixelShader(code, bytes, nullptr, &ps), entry);
        return ps;
    }

    void draw(const Vertex *vertices, unsigned count, ID3D11RenderTargetView *rt,
              ID3D11PixelShader *ps, ID3D11BlendState *blend, unsigned first, unsigned sample)
    {
        Vertex data[6] = {};
        memcpy(data, vertices, sizeof(Vertex) * count);
        const unsigned cb[4] = {first, sample, 0, 0};
        ctx->UpdateSubresource(vb.Get(), 0, nullptr, data, 0, 0);
        ctx->UpdateSubresource(params.Get(), 0, nullptr, cb, 0, 0);
        ctx->OMSetRenderTargets(1, &rt, nullptr);
        ctx->OMSetBlendState(blend, nullptr, ~0u);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->Draw(count, 0);
    }

    void render(const Vertex *vertices, unsigned count, ID3D11PixelShader *ps, bool hist, unsigned first)
    {
        const float zero[4] = {};
        ctx->ClearRenderTargetView(msRtv.Get(), zero);
        ctx->VSSetShader(geometryVs.Get(), nullptr, 0);
        draw(vertices, count, msRtv.Get(), ps, hist ? add.Get() : nullptr, first, 0);
    }

    Pixels read(unsigned sample)
    {
        ID3D11ShaderResourceView *srv = msSrv.Get();
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->VSSetShader(readVs.Get(), nullptr, 0);
        draw(full, 3, readRtv.Get(), readPs.Get(), nullptr, 0, sample);
        srv = nullptr;
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->CopyResource(staging.Get(), readTexture.Get());
        D3D11_MAPPED_SUBRESOURCE map;
        check(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Map (sample extract)");
        Pixels result;
        for (unsigned y = 0; y < extent; ++y)
            memcpy(result.rgba[y], static_cast<const char *>(map.pData) + y * map.RowPitch,
                   sizeof(result.rgba[y]));
        ctx->Unmap(staging.Get(), 0);
        return result;
    }
};

// D3D11 standard patterns: offsets in sixteenths, in sample-index order.
static const int sampleX4[] = {-2, 6, -6, 2}, sampleY4[] = {-6, -2, 2, 6};
static const int sampleX8[] = {1, -1, 5, -3, -5, -7, 3, 7}, sampleY8[] = {-3, 3, 1, -5, 5, -1, 7, -7};

static unsigned measureInterpolation(Probe &probe, unsigned samples)
{
    const int *sampleX = samples == 8 ? sampleX8 : sampleX4;
    unsigned errors = 0;
    for (unsigned frequency = 0; frequency < 2; ++frequency)
    {
        const char *entry = frequency ? "perSample" : "pixel";
        auto ps = frequency ? probe.pixelShader(entry, perSampleDxbc, sizeof(perSampleDxbc))
                            : probe.pixelShader(entry, pixelDxbc, sizeof(pixelDxbc));
        probe.render(full, 3, ps.Get(), false, 0);
        for (unsigned sample = 0; sample < samples; ++sample)
        {
            const Pixels p = probe.read(sample);
            for (unsigned x = 0; x < extent; ++x)
            {
                for (unsigned c = 0; c < 4; ++c)
                {
                    const int offset = c && frequency ? sampleX[sample] : 0;
                    const int want = c == 3 ? 255 : ((16 * x + 8 + offset) * 255 + 64) / 128;
                    const int got = p.rgba[3][x][c];
                    printf("interp,full,%s,%u,3,%u,%u,%d\n", entry, x, sample, c, got);
                    if (abs(want - got) > 1)
                        ++errors;
                }
            }
        }
    }
    fprintf(stderr, "Interpolation mismatches: %u / %u\n", errors, 2 * extent * samples * 4);
    return errors;
}

static unsigned measureEval(Probe &probe, unsigned samples, bool center)
{
    const int *sx = samples == 8 ? sampleX8 : sampleX4;
    const int *sy = samples == 8 ? sampleY8 : sampleY4;
    auto ps = probe.pixelShader("eval_sample_index", evalPixelDxbc, sizeof(evalPixelDxbc));
    probe.render(evalFull, 3, ps.Get(), false, samples - 1);
    unsigned errors = 0;
    for (unsigned sample = 0; sample < samples; ++sample)
    {
        const Pixels p = probe.read(sample);
        for (unsigned x = 0; x < extent; ++x)
        {
            const unsigned index = (x + 1) & (samples - 1);
            const double u = (16 * x + 8 + (center ? 0 : sx[index])) / 128.0;
            const double v = 1 - (16 * 3 + 8 + (center ? 0 : sy[index])) / 128.0;
            // Screen barycentrics are (1-u/2-v/2, u/2, v/2), with W = (1,2,4).
            const double expected[] = {u, (u / 2) / (1 - u / 4 - 3 * v / 8), v, 1};
            for (unsigned c = 0; c < 4; ++c)
            {
                const int got = p.rgba[3][x][c], want = static_cast<int>(255 * expected[c] + .5);
                printf("eval,full,%s,%u,3,%u,%u,%d\n",
                       center ? "eval_sample_index_center" : "eval_sample_index", x, sample, c, got);
                if (abs(want - got) > 1)
                    ++errors;
            }
        }
    }
    fprintf(stderr, "EvaluateAttributeAtSample mismatches: %u / %u\n", errors, extent * samples * 4);
    return errors;
}

static unsigned measureCoverage(Probe &probe)
{
    const struct { const char *name; const Vertex *v; unsigned count; } geometry[] = {
        {"inside", control, 3}, {"near_clipped", clipped, 3}, {"near_manual", manual, 6},
    };
    const struct { const char *name; const uint32_t *code; size_t bytes; bool filtered; } shaders[] = {
        {"pixelMask", pixelMaskDxbc, sizeof(pixelMaskDxbc), false},
        {"sampleMask", sampleMaskDxbc, sizeof(sampleMaskDxbc), false},
        {"filteredMask", filteredMaskDxbc, sizeof(filteredMaskDxbc), true},
    };
    unsigned coverageErrors = 0;
    for (const auto &g : geometry)
    {
        for (const auto &shader : shaders)
        {
            unsigned writes = 0;
            auto ps = probe.pixelShader(shader.name, shader.code, shader.bytes);
            for (unsigned first = 0; first < 16; first += 4)
            {
                probe.render(g.v, g.count, ps.Get(), true, first);
                for (unsigned sample = 0; sample < coverageSamples; ++sample)
                {
                    const Pixels p = probe.read(sample);
                    // Keep zero buckets too: rows are directly comparable across runs.
                    for (unsigned y = 0; y < extent; ++y)
                        for (unsigned x = 0; x < extent; ++x)
                        {
                            for (unsigned c = 0; c < 4; ++c)
                            {
                                const unsigned count = p.rgba[y][x][c];
                                writes += count;
                                if (shader.filtered && (sample & 1u) && count)
                                    ++coverageErrors;
                                printf("coverage,%s,%s,%u,%u,%u,%u,%u\n", g.name, shader.name,
                                       x, y, sample, first + c, count);
                            }
                        }
                }
            }
            if (!writes)
                ++coverageErrors;
        }
    }
    fprintf(stderr, "Coverage sanity errors: %u\n", coverageErrors);
    return coverageErrors;
}

static unsigned measureCentroid(Probe &probe, unsigned samples)
{
    const struct { const char *name; const uint32_t *code; size_t bytes; } cases[] = {
        {"linear", linearCentroidDxbc, sizeof(linearCentroidDxbc)},
        {"perspective", perspCentroidDxbc, sizeof(perspCentroidDxbc)},
    };
    unsigned errors = 0;
    const unsigned x = 4, y = 3;
    const int expectedCenter = ((16 * x + 8) * 255 + 64) / 128;
    for (const auto &c : cases)
    {
        auto ps = probe.pixelShader(c.name, c.code, c.bytes);
        for (unsigned edge = 0; edge < 2; ++edge)
        {
            const char *geometry = edge ? "edge" : "full";
            probe.render(edge ? centroidTriangle : full, 3, ps.Get(), false, 0);
            unsigned covered = 0, distinct = 0, mismatches = 0;
            for (unsigned sample = 0; sample < samples; ++sample)
            {
                const Pixels p = probe.read(sample);
                const auto &rgba = p.rgba[y][x];
                for (unsigned channel = 0; channel < 4; ++channel)
                    printf("centroid,%s,%s,%u,%u,%u,%u,%u\n", geometry, c.name, x, y, sample,
                           channel, unsigned(rgba[channel]));
                if (!rgba[3])
                    continue;
                ++covered;
                distinct += abs(int(rgba[1]) - rgba[0]) > 1;
                mismatches += rgba[3] != 255 || abs(int(rgba[0]) - expectedCenter) > 1 ||
                              abs(int(rgba[1]) - rgba[2]) > 1;
            }
            fprintf(stderr, "Centroid %s/%s: covered %u/%u, distinct from center %u, mismatches %u\n",
                    c.name, geometry, covered, samples, distinct, mismatches);
            errors += mismatches + (edge ? (!covered || covered == samples || distinct != covered)
                                         : (covered != samples || distinct != 0));
        }
    }
    return errors;
}

int main(int argc, char **argv)
{
    bool warp = false, interp = true, coverage = true, eval = false, centroid = false, center = false;
    unsigned samples = coverageSamples;
    for (int i = 1; i < argc; ++i)
    {
        if (!strcmp(argv[i], "--warp") && !warp)
            warp = true;
        else if (!strcmp(argv[i], "--interp-only") && interp && coverage)
            coverage = false;
        else if (!strcmp(argv[i], "--coverage-only") && interp && coverage)
            interp = false;
        else if (!strcmp(argv[i], "--eval-only") && interp && coverage)
        {
            eval = true;
            interp = coverage = false;
        }
        else if (!strcmp(argv[i], "--centroid-only") && interp && coverage)
        {
            centroid = true;
            interp = coverage = false;
        }
        else if (!strcmp(argv[i], "--samples=8") && samples == coverageSamples)
            samples = 8;
        else if (!strcmp(argv[i], "--center") && !center)
            center = true;
        else
        {
            fputs("Usage: msaa_clipper_probe [--warp] [--interp-only | --eval-only | --centroid-only | --coverage-only]"
                  " [--samples=8] [--center]\n", stderr);
            return 2;
        }
    }
    if (center && !eval)
    {
        fputs("--center requires --eval-only.\n", stderr);
        return 2;
    }
    if (samples == 8 && coverage)
    {
        fputs("--samples=8 requires --interp-only, --eval-only or --centroid-only; coverage is measured at 4x.\n", stderr);
        return 2;
    }
    Probe probe(warp, coverage, samples, eval, center);
    unsigned errors = 0;
    puts("kind,geometry,shader,x,y,sample,channel_or_mask,value");
    if (interp)
        errors += measureInterpolation(probe, samples);
    if (coverage)
        errors += measureCoverage(probe);
    if (eval)
        errors += measureEval(probe, samples, center);
    if (centroid)
        errors += measureCentroid(probe, samples);
    return errors ? 1 : 0;
}
