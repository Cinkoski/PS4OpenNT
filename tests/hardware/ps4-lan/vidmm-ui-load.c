/* SPDX-License-Identifier: GPL-3.0-or-later */
//go:build ps4probe

#define COBJMACROS

#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <stdlib.h>

enum { WIDTH = 1920, HEIGHT = 1032, MAX_BUFFERS = 24, BUFFER_BYTES = 8 * 1024 * 1024, PROBE_BYTES = 4096 };

#define release(api, ptr) do { if (ptr) api##_Release(ptr); } while (0)
#define check(call) do { \
    stage = #call; \
    hr = (call); \
    if (hr != S_OK) goto done; \
} while (0)

static BOOL sample(PFND3DKMT_QUERYSTATISTICS query, LUID luid, const char *phase, UINT frames)
{
    D3DKMT_QUERYSTATISTICS stats = {0};
    NTSTATUS status;
    UINT segments;

    stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    stats.AdapterLuid = luid;
    if ((status = query(&stats)) < 0)
    {
        printf("UI_LOAD_STATS_ERROR phase=%s status=%08lx\n", phase, (unsigned long)status);
        return FALSE;
    }
    segments = stats.QueryResult.AdapterInformation.NbSegments;
    if (!segments)
    {
        printf("UI_LOAD_STATS_ERROR phase=%s segments=0\n", phase);
        return FALSE;
    }
    for (UINT i = 0; i < segments; ++i)
    {
        ULONGLONG limit, resident;

        ZeroMemory(&stats, sizeof(stats));
        stats.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
        stats.AdapterLuid = luid;
        stats.QuerySegment.SegmentId = i;
        if ((status = query(&stats)) < 0)
            goto error;
        limit = stats.QueryResult.SegmentInformation.CommitLimit;
        resident = stats.QueryResult.SegmentInformation.BytesResident;

        ZeroMemory(&stats, sizeof(stats));
        stats.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;
        stats.AdapterLuid = luid;
        stats.hProcess = GetCurrentProcess();
        stats.QueryProcessSegment.SegmentId = i;
        if ((status = query(&stats)) < 0)
            goto error;
        printf("UI_LOAD_MEMORY phase=%s frames=%u segment=%u limit=%llu resident=%llu own=%llu\n",
               phase, frames, i, limit, resident, stats.QueryResult.ProcessSegmentInformation.BytesCommitted);
        continue;
error:
        printf("UI_LOAD_STATS_ERROR phase=%s segment=%u status=%08lx\n", phase, i, (unsigned long)status);
        return FALSE;
    }
    return TRUE;
}

static UINT pattern(UINT buffer, UINT offset)
{
    return 0x9e3779b1u * (offset + buffer + 1) ^ (buffer << 24);
}

static HRESULT verify_buffer(ID3D11DeviceContext *ctx, ID3D11Buffer *src, ID3D11Buffer *dst, UINT index, UINT offset)
{
    D3D11_BOX box = {offset, 0, 0, offset + PROBE_BYTES, 1, 1};
    D3D11_MAPPED_SUBRESOURCE mapped;
    const UINT *words;
    HRESULT hr;

    ID3D11DeviceContext_CopySubresourceRegion(ctx, (ID3D11Resource *)dst, 0, 0, 0, 0,
                                             (ID3D11Resource *)src, 0, &box);
    hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)dst, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr))
        return hr;
    words = mapped.pData;
    for (UINT i = 0; i < PROBE_BYTES / sizeof(*words); ++i)
    {
        UINT expected = pattern(index, offset + i * sizeof(*words));
        if (words[i] != expected)
        {
            printf("UI_LOAD_CORRUPTION index=%u offset=%u actual=%08x expected=%08x\n",
                   index, offset + i * (UINT)sizeof(*words), words[i], expected);
            hr = E_FAIL;
            break;
        }
    }
    ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)dst, 0);
    return hr;
}

static BOOL parse_uint(const char *text, UINT min, UINT max, UINT *value)
{
    char *end;
    unsigned long parsed;

    if (*text < '0' || *text > '9')
        return FALSE;
    parsed = strtoul(text, &end, 10);
    if (*end || parsed < min || parsed > max)
        return FALSE;
    *value = parsed;
    return TRUE;
}

int main(int argc, char **argv)
{
    static const float colors[2][4] = {{0.125f, 0.25f, 0.75f, 1.0f}, {0.75f, 0.25f, 0.125f, 1.0f}};
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *ctx = NULL;
    IDXGIDevice *dxgi = NULL;
    IDXGIAdapter *adapter = NULL;
    IDXGIFactory2 *factory = NULL;
    IDXGISwapChain1 *swapchain = NULL;
    IDCompositionDevice *composition = NULL;
    IDCompositionTarget *target = NULL;
    IDCompositionVisual *visual = NULL;
    ID3D11Texture2D *back = NULL;
    ID3D11RenderTargetView *rtv = NULL;
    ID3D11Buffer *buffers[MAX_BUFFERS] = {0}, *readback = NULL;
    DXGI_ADAPTER_DESC desc;
    DXGI_SWAP_CHAIN_DESC1 chain = {0};
    D3D11_BUFFER_DESC buffer = {0};
    DXGI_PRESENT_PARAMETERS present = {0};
    PFND3DKMT_QUERYSTATISTICS query;
    UINT *initial = NULL, seconds, count, frames = 0, checks = 0;
    ULONGLONG start, last_sample, max_frame = 0, max_readback = 0, max_present = 0;
    HWND window = NULL;
    HMODULE gdi = NULL;
    const char *stage = "query_export";
    HRESULT hr = E_FAIL;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc != 3 || !parse_uint(argv[1], 1, 120, &seconds) || !parse_uint(argv[2], 0, MAX_BUFFERS, &count))
    {
        fprintf(stderr, "usage: vidmm-ui-load.exe <seconds 1..120> <private 8 MiB buffers 0..24>\n");
        return 2;
    }
    gdi = LoadLibraryW(L"gdi32.dll");
    query = gdi ? (PFND3DKMT_QUERYSTATISTICS)GetProcAddress(gdi, "D3DKMTQueryStatistics") : NULL;
    if (!query)
        goto done;
    check(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                            NULL, 0, D3D11_SDK_VERSION, &device, NULL, &ctx));
    check(ID3D11Device_QueryInterface(device, &IID_IDXGIDevice, (void **)&dxgi));
    check(IDXGIDevice_GetAdapter(dxgi, &adapter));
    check(IDXGIAdapter_GetDesc(adapter, &desc));
    if (desc.VendorId != 0x1002 || desc.DeviceId != 0x9923)
    {
        stage = "expected_ps4_adapter";
        hr = E_FAIL;
        goto done;
    }
    printf("UI_LOAD_BEGIN pid=%lu vendor=%04x device=%04x seconds=%u private_buffers=%u private_bytes=%u\n",
           GetCurrentProcessId(), desc.VendorId, desc.DeviceId, seconds, count, count * BUFFER_BYTES);

    stage = "baseline";
    if (!sample(query, desc.AdapterLuid, "baseline", 0))
    {
        hr = E_FAIL;
        goto done;
    }
    if (count)
    {
        D3D11_SUBRESOURCE_DATA data = {0};

        stage = "initial_buffer";
        initial = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, BUFFER_BYTES);
        if (!initial)
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        data.pSysMem = initial;
        buffer.ByteWidth = BUFFER_BYTES;
        /* Dynamic CPU-writable buffers do not request the PS4 private VRAM preference. */
        buffer.Usage = D3D11_USAGE_DYNAMIC;
        buffer.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        for (UINT i = 0; i < count; ++i)
        {
            const UINT tail = BUFFER_BYTES - PROBE_BYTES;
            for (UINT j = 0; j < PROBE_BYTES; j += sizeof(*initial))
            {
                initial[j / sizeof(*initial)] = pattern(i, j);
                initial[(tail + j) / sizeof(*initial)] = pattern(i, tail + j);
            }
            check(ID3D11Device_CreateBuffer(device, &buffer, &data, &buffers[i]));
        }
        HeapFree(GetProcessHeap(), 0, initial);
        initial = NULL;
        buffer.ByteWidth = PROBE_BYTES;
        buffer.Usage = D3D11_USAGE_STAGING;
        buffer.BindFlags = 0;
        buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(ID3D11Device_CreateBuffer(device, &buffer, NULL, &readback));
        stage = "private_statistics";
        if (!sample(query, desc.AdapterLuid, "private", 0))
        {
            hr = E_FAIL;
            goto done;
        }
    }

    check(IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&factory));
    chain.Width = WIDTH;
    chain.Height = HEIGHT;
    chain.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    chain.SampleDesc.Count = 1;
    chain.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    chain.BufferCount = 3;
    chain.Scaling = DXGI_SCALING_STRETCH;
    chain.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    chain.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    check(IDXGIFactory2_CreateSwapChainForComposition(factory, (IUnknown *)device, &chain, NULL, &swapchain));
    check(IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&back));
    check(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &rtv));
    stage = "create_window";
    window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"static", L"VidMm UI load",
                             WS_POPUP | WS_VISIBLE, 40, 40, 480, 258, NULL, NULL, NULL, NULL);
    if (!window)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto done;
    }
    check(DCompositionCreateDevice(dxgi, &IID_IDCompositionDevice, (void **)&composition));
    check(IDCompositionDevice_CreateTargetForHwnd(composition, window, TRUE, &target));
    check(IDCompositionDevice_CreateVisual(composition, &visual));
    check(IDCompositionVisual_SetContent(visual, (IUnknown *)swapchain));
    check(IDCompositionTarget_SetRoot(target, visual));
    check(IDCompositionDevice_Commit(composition));

    start = last_sample = GetTickCount64();
    do
    {
        MSG msg;
        ULONGLONG t = GetTickCount64(), step, elapsed;

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                stage = "window_closed";
                hr = E_ABORT;
                goto done;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindow(window))
        {
            stage = "window_closed";
            hr = E_ABORT;
            goto done;
        }
        if (count)
        {
            UINT index = frames % count;
            UINT offset = (frames / count) % 2 ? BUFFER_BYTES - PROBE_BYTES : 0;

            step = GetTickCount64();
            check(verify_buffer(ctx, buffers[index], readback, index, offset));
            elapsed = GetTickCount64() - step;
            if (elapsed > max_readback)
                max_readback = elapsed;
            ++checks;
        }
        ID3D11DeviceContext_ClearRenderTargetView(ctx, rtv, colors[(frames / 15) % 2]);
        step = GetTickCount64();
        check(IDXGISwapChain1_Present1(swapchain, 1, 0, &present));
        elapsed = GetTickCount64() - step;
        if (elapsed > max_present)
            max_present = elapsed;
        ++frames;
        if (frames == 1 || t - last_sample >= 1000)
        {
            stage = "running_statistics";
            if (!sample(query, desc.AdapterLuid, "running", frames))
            {
                hr = E_FAIL;
                goto done;
            }
            last_sample = t;
        }
        elapsed = GetTickCount64() - t;
        if (elapsed > max_frame)
            max_frame = elapsed;
        if (elapsed < 33)
            Sleep((DWORD)(33 - elapsed));
    } while (GetTickCount64() - start < 1000ULL * seconds);
    if (count && checks < count * 2)
    {
        stage = "not_all_buffer_ends_checked";
        hr = E_FAIL;
    }
done:
    if (hr != S_OK)
        printf("UI_LOAD_ERROR stage=%s hr=%08lx\n", stage, (unsigned long)hr);
    printf("UI_LOAD_RESULT pass=%u frames=%u checks=%u max_work_ms=%llu max_readback_ms=%llu max_present_ms=%llu\n",
           hr == S_OK, frames, checks, max_frame, max_readback, max_present);
    release(IDCompositionVisual, visual);
    release(IDCompositionTarget, target);
    release(IDCompositionDevice, composition);
    if (window)
        DestroyWindow(window);
    release(ID3D11RenderTargetView, rtv);
    release(ID3D11Texture2D, back);
    release(IDXGISwapChain1, swapchain);
    release(IDXGIFactory2, factory);
    release(IDXGIAdapter, adapter);
    release(IDXGIDevice, dxgi);
    release(ID3D11Buffer, readback);
    for (UINT i = 0; i < MAX_BUFFERS; ++i)
        release(ID3D11Buffer, buffers[i]);
    release(ID3D11DeviceContext, ctx);
    release(ID3D11Device, device);
    if (initial)
        HeapFree(GetProcessHeap(), 0, initial);
    if (gdi)
        FreeLibrary(gdi);
    return hr == S_OK ? 0 : 1;
}
