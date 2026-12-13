/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     ID3D11Query Begin, End and GetData ordering
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif193@gmail.com>
 */

#include <apitest.h>
#include <initguid.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3dkmthk.h>
#include <ps4/ps4gpu_uapi.h>
#include <string.h>

#define QUERY_ORDER_WAIT_MS 5000

static HRESULT WaitForQuery(ID3D11DeviceContext *Context, ID3D11Query *Query)
{
    DWORD Start = GetTickCount();
    HRESULT Hr;

    do
    {
        Hr = Context->GetData(Query, NULL, 0, 0);
        if (Hr != S_FALSE) break;
        Sleep(1);
    } while (GetTickCount() - Start < QUERY_ORDER_WAIT_MS);
    return Hr;
}

static ID3D11Query *CreateOcclusionQuery(ID3D11Device *Device)
{
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION, 0};
    ID3D11Query *Query = NULL;
    HRESULT Hr = Device->CreateQuery(&Desc, &Query);

    ok(Hr == S_OK, "CreateQuery: %#lx\n", Hr);
    return Query;
}

static void TestNeverStarted(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    ID3D11Query *Query = CreateOcclusionQuery(Device);
    HRESULT Hr;

    if (!Query) return;
    Hr = Context->GetData(Query, NULL, 0, 0);
    ok(Hr == DXGI_ERROR_INVALID_CALL, "GetData on a new query: %#lx\n", Hr);
    Query->Release();
}

static void TestEndWithoutBegin(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    ID3D11Query *Query = CreateOcclusionQuery(Device);
    HRESULT Hr;

    if (!Query) return;
    Context->End(Query);
    Hr = WaitForQuery(Context, Query);
    trace("GetData after End without Begin: %#lx\n", Hr);
    ok(Hr == S_OK, "GetData after End without Begin: %#lx\n", Hr);
    Query->Release();
}

static void TestBeginTwice(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    ID3D11Query *Query = CreateOcclusionQuery(Device);
    HRESULT Hr;

    if (!Query) return;
    Context->Begin(Query);
    Hr = Context->GetData(Query, NULL, 0, 0);
    ok(Hr == DXGI_ERROR_INVALID_CALL, "GetData while active: %#lx\n", Hr);
    Context->Begin(Query);
    Hr = Context->GetData(Query, NULL, 0, 0);
    ok(Hr == DXGI_ERROR_INVALID_CALL, "GetData after a second Begin: %#lx\n", Hr);
    Context->End(Query);
    Hr = WaitForQuery(Context, Query);
    ok(Hr == S_OK, "GetData after Begin, Begin, End: %#lx\n", Hr);
    Context->End(Query);
    Hr = WaitForQuery(Context, Query);
    trace("GetData after a second End: %#lx\n", Hr);
    ok(Hr == S_OK, "GetData after a second End: %#lx\n", Hr);
    Query->Release();
}

static void TestBeginBoundPredicate(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    ID3D11Predicate *Predicate = NULL;
    ID3D11Query *Query;
    HRESULT Hr = Device->CreatePredicate(&Desc, &Predicate);

    ok(Hr == S_OK, "CreatePredicate: %#lx\n", Hr);
    if (!Predicate) return;
    Query = static_cast<ID3D11Query *>(static_cast<ID3D11Asynchronous *>(Predicate));
    Context->Begin(Predicate);
    Context->End(Predicate);
    Hr = WaitForQuery(Context, Query);
    ok(Hr == S_OK, "GetData on an ended predicate: %#lx\n", Hr);
    Context->SetPredication(Predicate, FALSE);
    Context->Begin(Predicate);
    Hr = Context->GetData(Predicate, NULL, 0, 0);
    trace("GetData after Begin of the bound predicate: %#lx\n", Hr);
    ok(Hr == DXGI_ERROR_INVALID_CALL, "GetData after Begin of the bound predicate: %#lx\n", Hr);
    Context->End(Predicate);
    Hr = WaitForQuery(Context, Query);
    trace("GetData after End of the bound predicate: %#lx\n", Hr);
    ok(Hr == S_OK, "GetData after End of the bound predicate: %#lx\n", Hr);
    Context->SetPredication(NULL, FALSE);
    Predicate->Release();
}

static void TestEventBatches(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    const D3D11_QUERY_DESC Desc = {D3D11_QUERY_EVENT, 0};
    const D3D11_TEXTURE2D_DESC TextureDesc = {16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    const FLOAT Color[] = {0.0f, 0.0f, 1.0f, 1.0f};
    ID3D11Query *Queries[3] = {};
    ID3D11Texture2D *Texture = NULL;
    ID3D11RenderTargetView *View = NULL;
    const BOOL Sentinel = 0x12345678;
    BOOL Data;
    DWORD Start;
    HRESULT Hr;

    for (UINT i = 0; i < ARRAYSIZE(Queries); ++i)
    {
        Hr = Device->CreateQuery(&Desc, &Queries[i]);
        ok(Hr == S_OK, "CreateQuery(EVENT %u): %#lx\n", i, Hr);
        if (FAILED(Hr)) goto Cleanup;
    }
    Hr = Device->CreateTexture2D(&TextureDesc, NULL, &Texture);
    ok(Hr == S_OK, "CreateTexture2D: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateRenderTargetView(Texture, NULL, &View);
    ok(Hr == S_OK, "CreateRenderTargetView: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;

    Context->ClearRenderTargetView(View, Color);
    Context->End(Queries[0]);
    Start = GetTickCount();
    do
    {
        Data = Sentinel;
        Hr = Context->GetData(Queries[0], &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (Hr != S_FALSE || Data != Sentinel) break;
        Sleep(1);
    } while (GetTickCount() - Start < 40);
    trace("EVENT polling before an explicit flush: %#lx\n", Hr);
    ok((Hr == S_FALSE && Data == Sentinel) || (Hr == S_OK && Data == TRUE),
       "EVENT poll: %#lx, data %#x\n", Hr, Data);

    Context->Flush();
    Context->End(Queries[1]); // No new rendering since the preceding submission.
    Context->ClearRenderTargetView(View, Color);
    Context->End(Queries[2]);
    Context->Flush();
    for (UINT i = 0; i < 2; ++i)
    {
        Hr = WaitForQuery(Context, Queries[i]);
        ok(Hr == S_OK, "Wait for EVENT %u after a later submission: %#lx\n", i, Hr);
        Data = FALSE;
        Hr = Context->GetData(Queries[i], &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        ok(Hr == S_OK && Data == TRUE, "Read EVENT %u: %#lx, data %d\n", i, Hr, Data);
    }

    Context->ClearRenderTargetView(View, Color);
    Context->End(Queries[2]);
    Queries[2]->Release();
    Queries[2] = NULL;
    Context->End(Queries[0]);
    Hr = WaitForQuery(Context, Queries[0]);
    ok(Hr == S_OK, "Wait for a reissued EVENT with normal GetData: %#lx\n", Hr);

Cleanup:
    if (View) View->Release();
    if (Texture) Texture->Release();
    for (auto *Query : Queries)
    {
        if (Query) Query->Release();
    }
}

static bool ReadPs4TimestampFrequency(ID3D11Device *Device, UINT *Frequency)
{
    IDXGIDevice *DxgiDevice = NULL;
    IDXGIAdapter *Adapter = NULL;
    DXGI_ADAPTER_DESC Desc = {};
    HRESULT Hr = Device->QueryInterface(IID_IDXGIDevice, reinterpret_cast<void **>(&DxgiDevice));
    if (SUCCEEDED(Hr))
    {
        Hr = DxgiDevice->GetAdapter(&Adapter);
        DxgiDevice->Release();
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Adapter->GetDesc(&Desc);
        Adapter->Release();
    }
    ok(SUCCEEDED(Hr), "Get timestamp test device's DXGI adapter: %#lx\n", Hr);
    if (FAILED(Hr)) return false;

    D3DKMT_OPENADAPTERFROMLUID Open = {};
    Open.AdapterLuid = Desc.AdapterLuid;
    NTSTATUS Status = D3DKMTOpenAdapterFromLuid(&Open);
    ok(Status >= 0, "Open timestamp test adapter by LUID: %#lx\n", Status);
    if (Status < 0) return false;

    PS4GPU_ESCAPE_QUERY_INFO Info = {};
    Info.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Info.Header.Op = PS4GPU_ESCAPE_OP_QUERY_INFO;
    Info.Header.Size = sizeof(Info);
    Info.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    D3DKMT_ESCAPE Escape = {};
    Escape.hAdapter = Open.hAdapter;
    Escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Escape.pPrivateDriverData = &Info;
    Escape.PrivateDriverDataSize = sizeof(Info);
    Status = D3DKMTEscape(&Escape);
    D3DKMT_CLOSEADAPTER Close = {Open.hAdapter};
    D3DKMTCloseAdapter(&Close);
    ok(Status >= 0 && Info.Header.Status == 0, "PS4 query info: %#lx, driver status %#lx\n",
       Status, Info.Header.Status);
    if (Status < 0 || Info.Header.Status != 0) return false;
    *Frequency = Info.ExperimentalTimestampHz;
    trace("PS4 adapter advertises %u Hz for GPU timestamps (0 = disabled)\n", *Frequency);
    return true;
}

static void TestTimestampContinuity(ID3D11Device *Device, ID3D11DeviceContext *Context,
                                    bool RequireGpu, UINT ExpectedGpuHz)
{
    const D3D11_QUERY_DESC TimestampDesc = {D3D11_QUERY_TIMESTAMP, 0};
    const D3D11_QUERY_DESC DisjointDesc = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_TEXTURE2D_DESC LoadDesc = {512, 512, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ID3D11Texture2D *Target = NULL, *Staging = NULL;
    ID3D11RenderTargetView *TargetView = NULL;
    ID3D11Query *Timestamps[2] = {}, *Disjoint = NULL;
    LARGE_INTEGER Frequency;
    HRESULT Hr;

    if (Device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
    {
        ok(!RequireGpu, "The PS4 GPU timestamp probe requires FL 11_0 or later\n");
        return;
    }
    if (!QueryPerformanceFrequency(&Frequency) || Frequency.QuadPart <= 0)
    {
        if (RequireGpu)
            ok(false, "QPC is unavailable for the PS4 GPU timestamp probe\n");
        else
            skip("QPC is unavailable for the timestamp continuity probe\n");
        return;
    }
    for (auto &Query : Timestamps)
    {
        Hr = Device->CreateQuery(&TimestampDesc, &Query);
        ok(Hr == S_OK, "Create timestamp query: %#lx\n", Hr);
        if (Hr != S_OK) goto Cleanup;
    }
    Hr = Device->CreateQuery(&DisjointDesc, &Disjoint);
    ok(Hr == S_OK, "Create disjoint query: %#lx\n", Hr);
    if (Hr != S_OK) goto Cleanup;
    if (RequireGpu)
    {
        Hr = Device->CreateTexture2D(&LoadDesc, NULL, &Target);
        if (SUCCEEDED(Hr)) Hr = Device->CreateRenderTargetView(Target, NULL, &TargetView);
        LoadDesc.Usage = D3D11_USAGE_STAGING;
        LoadDesc.BindFlags = 0;
        LoadDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(Hr)) Hr = Device->CreateTexture2D(&LoadDesc, NULL, &Staging);
        ok(Hr == S_OK, "Create timestamp workload resources: %#lx\n", Hr);
        if (FAILED(Hr)) goto Cleanup;
    }

    for (UINT Interval = 0; Interval < 2; ++Interval)
    {
        LARGE_INTEGER Issued[2], Completed[2];
        UINT64 Ticks[2] = {};
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT Data = {};
        const bool Loaded = RequireGpu && Interval == 1;
        bool ReadTimestamps = true;

        Context->Begin(Disjoint);
        for (UINT i = 0; i < ARRAYSIZE(Timestamps); ++i)
        {
            if (i && Loaded)
            {
                const FLOAT Red[] = {1, 0, 0, 1}, Green[] = {0, 1, 0, 1};
                for (UINT Clear = 0; Clear < 16; ++Clear)
                    Context->ClearRenderTargetView(TargetView, Clear & 1 ? Green : Red);
            }
            else if (i) Sleep(100);
            const BOOL HaveIssue = QueryPerformanceCounter(&Issued[i]);
            Context->End(Timestamps[i]);
            Context->Flush();
            Hr = WaitForQuery(Context, Timestamps[i]);
            if (Hr == S_OK)
                Hr = Context->GetData(Timestamps[i], &Ticks[i], sizeof(Ticks[i]),
                                      D3D11_ASYNC_GETDATA_DONOTFLUSH);
            const BOOL HaveCompletion = QueryPerformanceCounter(&Completed[i]);
            ok(Hr == S_OK, "Interval %u timestamp %u: %#lx\n", Interval, i, Hr);
            ok(HaveIssue && HaveCompletion, "Interval %u sample %u: QPC unavailable\n", Interval, i);
            if (Hr != S_OK || !HaveIssue || !HaveCompletion)
            {
                ReadTimestamps = false;
                break;
            }
        }
        Context->End(Disjoint);
        if (!ReadTimestamps) break;
        Hr = WaitForQuery(Context, Disjoint);
        if (Hr == S_OK)
            Hr = Context->GetData(Disjoint, &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        ok(Hr == S_OK, "Interval %u disjoint query: %#lx\n", Interval, Hr);
        if (Hr != S_OK) break;

        // Each timestamp is bracketed by its CPU issue and completion observations.
        const double Lower = (Issued[1].QuadPart - Completed[0].QuadPart) / (double)Frequency.QuadPart;
        const double Upper = (Completed[1].QuadPart - Issued[0].QuadPart) / (double)Frequency.QuadPart;
        const bool Forward = Ticks[1] > Ticks[0];
        const double Elapsed = Forward && Data.Frequency ? (Ticks[1] - Ticks[0]) / (double)Data.Frequency : 0.0;
        const bool Consistent = Forward && Data.Frequency &&
            Elapsed >= Lower * 0.9 && Elapsed <= Upper * 1.1;
        trace("Interval %u: ticks %llu -> %llu, frequency %llu Hz, disjoint %u; "
              "timestamp delta %.3f ms, QPC bounds [%.3f, %.3f] ms (%s)\n", Interval,
              (unsigned long long)Ticks[0], (unsigned long long)Ticks[1],
              (unsigned long long)Data.Frequency, (UINT)Data.Disjoint,
              Elapsed * 1000.0, Lower * 1000.0, Upper * 1000.0,
              Consistent ? "consistent" : Ticks[1] < Ticks[0] ? "backwards" :
              !Forward ? "stalled" : !Data.Frequency ? "no frequency" : "outside QPC bounds");
        ok(Data.Disjoint || Consistent, "Interval %u reported unreliable timestamps as non-disjoint\n", Interval);
        if (RequireGpu)
        {
            // The PS4 fallback captures QPC synchronously at End and reports its exact frequency.
            const bool QpcFrequency = Data.Frequency == (UINT64)Frequency.QuadPart;
            bool QpcTicks = true;
            for (UINT i = 0; i < ARRAYSIZE(Ticks); ++i)
                QpcTicks = QpcTicks && Ticks[i] >= (UINT64)Issued[i].QuadPart &&
                                      Ticks[i] <= (UINT64)Completed[i].QuadPart;
            const bool Fallback = QpcFrequency && QpcTicks && !Data.Disjoint;
            const bool Native = ExpectedGpuHz && Data.Frequency == ExpectedGpuHz &&
                Data.Disjoint && (!QpcFrequency || !QpcTicks);
            trace("Interval %u PS4 source: %s (QPC %llu Hz, raw ticks %s local QPC bounds)\n",
                  Interval, Fallback ? "QPC fallback" : Native ? "native timestamp path" : "unconfirmed",
                  (unsigned long long)Frequency.QuadPart, QpcTicks ? "inside" : "outside");
            ok(Native,
               "Interval %u did not establish native PS4 timestamps: %s\n",
               Interval, Fallback ? "QPC fallback" : "unexpected or ambiguous result");
            ok(Consistent, "Native timestamp interval %u (%s) is not forward and within QPC bounds\n",
               Interval, Loaded ? "render-target workload" : "idle");
        }
        if (Loaded)
        {
            D3D11_MAPPED_SUBRESOURCE Mapped = {};
            Context->CopyResource(Staging, Target);
            Hr = Context->Map(Staging, 0, D3D11_MAP_READ, 0, &Mapped);
            ok(Hr == S_OK, "Read timestamp workload target: %#lx\n", Hr);
            if (SUCCEEDED(Hr))
            {
                const auto *Bytes = static_cast<const BYTE *>(Mapped.pData);
                UINT First, Last;
                memcpy(&First, Bytes, sizeof(First));
                memcpy(&Last, Bytes + (LoadDesc.Height - 1) * Mapped.RowPitch +
                       (LoadDesc.Width - 1) * sizeof(Last), sizeof(Last));
                ok(First == 0xff00ff00 && Last == First, "Timestamp workload result: %#x, %#x\n", First, Last);
                Context->Unmap(Staging, 0);
            }
        }
    }

Cleanup:
    if (Staging) Staging->Release();
    if (TargetView) TargetView->Release();
    if (Target) Target->Release();
    if (Disjoint) Disjoint->Release();
    for (auto *Query : Timestamps)
        if (Query) Query->Release();
}

static void TestTimingAndStatisticsBatches(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    const D3D11_QUERY_DESC Descs[] = {
        {D3D11_QUERY_TIMESTAMP, 0},
        {D3D11_QUERY_TIMESTAMP_DISJOINT, 0},
        {D3D11_QUERY_PIPELINE_STATISTICS, 0},
    };
    const D3D11_TEXTURE2D_DESC TextureDesc = {16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    const FLOAT Color[] = {0.0f, 1.0f, 0.0f, 1.0f};
    ID3D11Query *Queries[ARRAYSIZE(Descs)] = {};
    ID3D11Texture2D *Texture = NULL;
    ID3D11RenderTargetView *View = NULL;
    union QueryData
    {
        UINT64 Timestamp;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT Disjoint;
        D3D11_QUERY_DATA_PIPELINE_STATISTICS Statistics;
    };
    const UINT Sizes[] = {sizeof(UINT64), sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT),
        sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS)};
    HRESULT Hr;

    for (UINT i = 0; i < ARRAYSIZE(Queries); ++i)
    {
        Hr = Device->CreateQuery(&Descs[i], &Queries[i]);
        ok(Hr == S_OK, "CreateQuery(%u): %#lx\n", Descs[i].Query, Hr);
        if (FAILED(Hr)) goto Cleanup;
    }
    Hr = Device->CreateTexture2D(&TextureDesc, NULL, &Texture);
    ok(Hr == S_OK, "CreateTexture2D: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateRenderTargetView(Texture, NULL, &View);
    ok(Hr == S_OK, "CreateRenderTargetView: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;

    for (UINT Batch = 0; Batch < 2; ++Batch)
    {
        Context->Begin(Queries[1]);
        Context->Begin(Queries[2]);
        Context->ClearRenderTargetView(View, Color);
        for (auto *Query : Queries)
            Context->End(Query);

        for (UINT i = 0; i < ARRAYSIZE(Queries); ++i)
        {
            QueryData Data, Sentinel;
            memset(&Sentinel, 0x5a, sizeof(Sentinel));
            memcpy(&Data, &Sentinel, sizeof(Data));
            Hr = Context->GetData(Queries[i], &Data, Sizes[i], D3D11_ASYNC_GETDATA_DONOTFLUSH);
            trace("Batch %u query %u before Flush: %#lx\n", Batch, Descs[i].Query, Hr);
            ok(Hr == S_OK || (Hr == S_FALSE && !memcmp(&Data, &Sentinel, sizeof(Data))),
               "Batch %u query %u: unexpected poll result %#lx or write while pending\n",
               Batch, Descs[i].Query, Hr);
        }
        Context->Flush();
        Context->ClearRenderTargetView(View, Color);
        Context->Flush();

        for (UINT i = 0; i < ARRAYSIZE(Queries); ++i)
        {
            QueryData Data = {};
            Hr = WaitForQuery(Context, Queries[i]);
            ok(Hr == S_OK, "Batch %u query %u did not complete: %#lx\n", Batch, Descs[i].Query, Hr);
            Hr = Context->GetData(Queries[i], &Data, Sizes[i], D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK, "Batch %u query %u data read: %#lx\n", Batch, Descs[i].Query, Hr);
            if (Hr != S_OK) continue;
            if (i == 0)
                trace("Batch %u timestamp: %llu ticks\n", Batch, (unsigned long long)Data.Timestamp);
            if (i == 1)
            {
                trace("Batch %u timestamp frequency: %llu Hz, disjoint: %u\n", Batch,
                      (unsigned long long)Data.Disjoint.Frequency, (UINT)Data.Disjoint.Disjoint);
                ok(Data.Disjoint.Disjoint || Data.Disjoint.Frequency != 0,
                   "A non-disjoint interval has zero frequency\n");
            }
            if (i == 2)
                ok(!Data.Statistics.IAVertices && !Data.Statistics.IAPrimitives,
                   "An interval containing only a clear reported IA work\n");
        }
    }

Cleanup:
    if (View) View->Release();
    if (Texture) Texture->Release();
    for (auto *Query : Queries)
    {
        if (Query) Query->Release();
    }
}

static void TestPredicatedDraws(ID3D11Device *Device, ID3D11DeviceContext *Context,
        ID3D11RenderTargetView *View, ID3D11PixelShader *Ps)
{
    const D3D11_QUERY_DESC Desc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    const D3D11_VIEWPORT Visible = {0, 0, 16, 16, 0, 1};
    const D3D11_VIEWPORT OffTarget = {16, 0, 16, 16, 0, 1};
    ID3D11Predicate *Predicate = NULL;
    HRESULT Hr = Device->CreatePredicate(&Desc, &Predicate);
    ok(Hr == S_OK, "Create draw predicate: %#lx\n", Hr);
    if (!Predicate) return;
    ID3D11Query *Observed = CreateOcclusionQuery(Device);
    if (!Observed)
    {
        Predicate->Release();
        return;
    }

    Context->OMSetRenderTargets(1, &View, NULL);
    Context->PSSetShader(Ps, NULL, 0);
    for (unsigned Pass = 0; Pass < 8; ++Pass)
    {
        const BOOL HasSamples = Pass & 1;
        const BOOL PredicateValue = Pass >= 6 ? FALSE : (Pass >> 1) & 1;
        const bool DrawExpected = Pass == 4 || HasSamples != PredicateValue;
        UINT64 Samples = ~0ULL;
        BOOL Result = !HasSamples;

        Context->Begin(Predicate);
        if (HasSamples && Pass < 6)
            Context->Draw(3, 0);
        if (Pass == 5)
        {
            Context->Flush();
            Context->RSSetViewports(1, &OffTarget);
            Context->Draw(3, 0);
            Context->RSSetViewports(1, &Visible);
        }
        if (Pass >= 6)
        {
            Context->RSSetViewports(1, &OffTarget);
            for (UINT i = 0; i < 17; ++i)
                Context->Draw(3, 0);
            Context->Flush();
            if (HasSamples)
                Context->RSSetViewports(1, &Visible);
            Context->Draw(3, 0);
            Context->RSSetViewports(1, &Visible);
        }
        Context->End(Predicate);
        Context->SetPredication(Predicate, PredicateValue);
        if (Pass == 4)
            Context->SetPredication(NULL, FALSE);
        Context->Begin(Observed);
        Context->Draw(3, 0);
        Context->End(Observed);
        Context->SetPredication(NULL, FALSE);

        // Neither query is read until after the predicated commands have been issued.
        Hr = WaitForQuery(Context, Observed);
        ok(Hr == S_OK, "Wait for predicated draw, pass %u: %#lx\n", Pass, Hr);
        if (Hr == S_OK)
        {
            Hr = Context->GetData(Observed, &Samples, sizeof(Samples), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK && (Samples != 0) == DrawExpected,
                    "Predicated draw, pass %u: %#lx, samples %I64u, draw expected %u\n",
                    Pass, Hr, Samples, static_cast<unsigned>(DrawExpected));
        }
        Hr = WaitForQuery(Context, Predicate);
        ok(Hr == S_OK, "Wait for predicate, pass %u: %#lx\n", Pass, Hr);
        if (Hr == S_OK)
        {
            Hr = Context->GetData(Predicate, &Result, sizeof(Result), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK && !!Result == HasSamples,
                    "Predicate result, pass %u: %#lx, got %d, expected %d\n", Pass, Hr, Result, HasSamples);
        }
    }
    Observed->Release();
    Predicate->Release();
}

static void TestPredicatedResource(ID3D11Device *Device, ID3D11DeviceContext *Context,
        ID3D11Texture2D *Texture, ID3D11RenderTargetView *View)
{
    const D3D11_QUERY_DESC QueryDesc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    const FLOAT Red[] = {1, 0, 0, 1}, Green[] = {0, 1, 0, 1};
    D3D11_TEXTURE2D_DESC Desc;
    ID3D11Texture2D *Readback = NULL;
    ID3D11Texture2D *Source = NULL;
    ID3D11Predicate *Predicate = NULL;

    Texture->GetDesc(&Desc);
    UINT Pixels[16 * 16];
    for (UINT &Pixel : Pixels)
        Pixel = 0xff00ff00;
    const D3D11_SUBRESOURCE_DATA Initial = {Pixels, 16 * sizeof(UINT), 0};
    HRESULT Hr = Device->CreateTexture2D(&Desc, &Initial, &Source);
    ok(Hr == S_OK, "Create predicated copy source: %#lx\n", Hr);
    if (FAILED(Hr)) return;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Hr = Device->CreateTexture2D(&Desc, NULL, &Readback);
    ok(Hr == S_OK, "Create predicated clear readback: %#lx\n", Hr);
    if (FAILED(Hr)) { Source->Release(); return; }
    Hr = Device->CreatePredicate(&QueryDesc, &Predicate);
    ok(Hr == S_OK, "Create clear predicate: %#lx\n", Hr);
    if (SUCCEEDED(Hr))
    {
        Context->OMSetRenderTargets(0, NULL, NULL);
        Context->Begin(Predicate);
        Context->End(Predicate);
        for (UINT pass = 0; pass < 6; ++pass)
        {
            D3D11_MAPPED_SUBRESOURCE Map = {};
            const bool update = pass >= 4, copy = pass >= 2 && !update, execute = (pass & 1) != 0;
            const UINT expected = execute ? 0xff00ff00 : 0xff0000ff;
            Context->ClearRenderTargetView(View, Red);
            Context->SetPredication(Predicate, execute);
            if (update)
                Context->UpdateSubresource(Texture, 0, NULL, Pixels, 16 * sizeof(UINT), 0);
            else if (copy)
                Context->CopyResource(Texture, Source);
            else
                Context->ClearRenderTargetView(View, Green);
            Context->SetPredication(NULL, FALSE);
            Context->CopyResource(Readback, Texture);
            Hr = Context->Map(Readback, 0, D3D11_MAP_READ, 0, &Map);
            ok(Hr == S_OK, "Map predicated resource result, pass %u: %#lx\n", pass, Hr);
            if (SUCCEEDED(Hr))
            {
                UINT bad = 0;
                for (UINT y = 0; y < Desc.Height; ++y)
                {
                    const UINT *row = reinterpret_cast<const UINT *>(static_cast<const BYTE *>(Map.pData) + y * Map.RowPitch);
                    for (UINT x = 0; x < Desc.Width; ++x)
                        bad += row[x] != expected;
                }
                ok(!bad, "Predicated %s execute=%u: %u incorrect pixels, expected %#x\n",
                        update ? "update" : copy ? "copy" : "clear", (unsigned)execute, bad, expected);
                Context->Unmap(Readback, 0);
            }
        }
        Predicate->Release();
    }
    Readback->Release();
    Source->Release();
}

static void TestPredicatedBcUpdate(ID3D11Device *Device, ID3D11DeviceContext *Context)
{
    const D3D11_QUERY_DESC QueryDesc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    const D3D11_BOX Box = {28, 4, 0, 40, 12, 1};
    D3D11_TEXTURE2D_DESC Desc = {40, 32, 1, 1, DXGI_FORMAT_BC1_UNORM, {1, 0},
        D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    UINT64 Original[8][10], Patch[2][4];
    const D3D11_SUBRESOURCE_DATA Initial = {Original, sizeof(Original[0]), 0};
    ID3D11Texture2D *Texture = NULL, *Readback = NULL;
    ID3D11Predicate *Predicate = NULL;
    HRESULT Hr;

    for (UINT y = 0; y < 8; ++y)
        for (UINT x = 0; x < 10; ++x)
            Original[y][x] = 1 + 10 * y + x;
    for (UINT y = 0; y < 2; ++y)
        for (UINT x = 0; x < 4; ++x)
            Patch[y][x] = 100 + 4 * y + x;

    Hr = Device->CreateTexture2D(&Desc, &Initial, &Texture);
    ok(Hr == S_OK, "Create predicated BC1 texture: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Desc.Usage = D3D11_USAGE_STAGING;
    Desc.BindFlags = 0;
    Desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Hr = Device->CreateTexture2D(&Desc, NULL, &Readback);
    ok(Hr == S_OK, "Create predicated BC1 readback: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreatePredicate(&QueryDesc, &Predicate);
    ok(Hr == S_OK, "Create BC1 predicate: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;

    Context->Begin(Predicate);
    Context->End(Predicate);
    for (UINT pass = 0; pass < 2; ++pass)
    {
        D3D11_MAPPED_SUBRESOURCE Map = {};
        Context->SetPredication(Predicate, pass != 0);
        Context->UpdateSubresource(Texture, 0, &Box, Patch, sizeof(Patch[0]), 0);
        Context->SetPredication(NULL, FALSE);
        Context->CopyResource(Readback, Texture);
        Hr = Context->Map(Readback, 0, D3D11_MAP_READ, 0, &Map);
        ok(Hr == S_OK, "Map predicated BC1 result, pass %u: %#lx\n", pass, Hr);
        if (SUCCEEDED(Hr))
        {
            UINT bad = 0;
            for (UINT y = 0; y < 8; ++y)
            {
                const UINT64 *Row = reinterpret_cast<const UINT64 *>(static_cast<const BYTE *>(Map.pData) + y * Map.RowPitch);
                for (UINT x = 0; x < 10; ++x)
                    bad += Row[x] != (pass && y >= 1 && y < 3 && x >= 7 ? Patch[y - 1][x - 7] : Original[y][x]);
            }
            ok(!bad, "Predicated BC1 update, pass %u: %u incorrect blocks\n", pass, bad);
            Context->Unmap(Readback, 0);
        }
    }

Cleanup:
    if (Predicate) Predicate->Release();
    if (Readback) Readback->Release();
    if (Texture) Texture->Release();
}

static void TestDrawQueries(ID3D11Device *Device, ID3D11DeviceContext *Context,
        decltype(&D3DCompile) Compile, bool HardwareStats)
{
    static const char Source[] =
        "float4 vs(uint id : SV_VertexID) : SV_Position {"
        "return float4(id == 1 ? 0.5 : -0.5, id == 2 ? -0.5 : 0.5, 0, 1); }"
        "float4 ps() : SV_Target { return float4(1, 0, 0, 1); }";
    const D3D11_TEXTURE2D_DESC Desc = {16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
        {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    D3D11_TEXTURE2D_DESC DepthDesc = Desc;
    const D3D11_VIEWPORT Viewport = {0, 0, 16, 16, 0, 1};
    D3D11_RASTERIZER_DESC RasterDesc = {};
    const D3D11_QUERY_DESC QueryDesc = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
    const D3D11_QUERY_DESC OcclusionDesc = {D3D11_QUERY_OCCLUSION, 0};
    D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};
    UINT64 Samples = 0, BoundSamples = 0;
    ID3DBlob *VsCode = NULL, *PsCode = NULL;
    ID3D11Texture2D *Texture = NULL, *Depth = NULL;
    ID3D11RenderTargetView *View = NULL;
    ID3D11DepthStencilView *Dsv = NULL;
    ID3D11VertexShader *Vs = NULL;
    ID3D11PixelShader *Ps = NULL;
    ID3D11RasterizerState *Raster = NULL;
    ID3D11Query *Query = NULL, *Occlusion = NULL;
    HRESULT Hr;

    RasterDesc.FillMode = D3D11_FILL_SOLID;
    RasterDesc.CullMode = D3D11_CULL_NONE;
    RasterDesc.DepthClipEnable = TRUE;
    Hr = Compile(Source, sizeof(Source) - 1, NULL, NULL, NULL, "vs", "vs_5_0", 0, 0, &VsCode, NULL);
    ok(Hr == S_OK, "Compile statistics VS: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Compile(Source, sizeof(Source) - 1, NULL, NULL, NULL, "ps", "ps_5_0", 0, 0, &PsCode, NULL);
    ok(Hr == S_OK, "Compile statistics PS: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateVertexShader(VsCode->GetBufferPointer(), VsCode->GetBufferSize(), NULL, &Vs);
    ok(Hr == S_OK, "Create statistics VS: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreatePixelShader(PsCode->GetBufferPointer(), PsCode->GetBufferSize(), NULL, &Ps);
    ok(Hr == S_OK, "Create statistics PS: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateTexture2D(&Desc, NULL, &Texture);
    ok(Hr == S_OK, "Create statistics target: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateRenderTargetView(Texture, NULL, &View);
    ok(Hr == S_OK, "Create statistics RTV: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateRasterizerState(&RasterDesc, &Raster);
    ok(Hr == S_OK, "Create query rasterizer: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;

    Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Context->RSSetViewports(1, &Viewport);
    Context->RSSetState(Raster);
    Context->VSSetShader(Vs, NULL, 0);
    if (!HardwareStats)
    {
        TestPredicatedDraws(Device, Context, View, Ps);
        TestPredicatedResource(Device, Context, Texture, View);
        TestPredicatedBcUpdate(Device, Context);
        goto Cleanup;
    }

    DepthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    DepthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    Hr = Device->CreateTexture2D(&DepthDesc, NULL, &Depth);
    ok(Hr == S_OK, "Create statistics depth target: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateDepthStencilView(Depth, NULL, &Dsv);
    ok(Hr == S_OK, "Create statistics DSV: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateQuery(&QueryDesc, &Query);
    ok(Hr == S_OK, "Create draw statistics query: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;
    Hr = Device->CreateQuery(&OcclusionDesc, &Occlusion);
    ok(Hr == S_OK, "Create concurrent occlusion query: %#lx\n", Hr);
    if (FAILED(Hr)) goto Cleanup;

    for (unsigned Pass = 0; Pass < 4; ++Pass)
    {
        const bool BindPs = Pass < 2;
        const bool BindDepth = Pass == 3;
        const bool Rasterize = BindPs || BindDepth;
        if (BindDepth)
            Context->ClearDepthStencilView(Dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);
        Context->OMSetRenderTargets(Pass == 0 ? 1 : 0, Pass == 0 ? &View : NULL, BindDepth ? Dsv : NULL);
        Context->PSSetShader(BindPs ? Ps : NULL, NULL, 0);
        Context->Begin(Query);
        Context->Begin(Occlusion);
        Context->Draw(3, 0);
        Context->End(Occlusion);
        Context->End(Query);
        Hr = WaitForQuery(Context, Query);
        ok(Hr == S_OK, "Wait for draw statistics, pass %u: %#lx\n", Pass, Hr);
        if (Hr == S_OK)
        {
            Hr = Context->GetData(Query, &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK && Data.IAVertices == 3 && Data.IAPrimitives == 1 && Data.VSInvocations == 3 &&
                    Data.CInvocations == Rasterize && Data.CPrimitives == Rasterize &&
                    (Data.PSInvocations > 0) == BindPs && Data.CSInvocations == 0,
                    "Draw counters, pass %u: %#lx IA %I64u/%I64u VS %I64u clip %I64u/%I64u PS %I64u CS %I64u\n",
                    Pass, Hr, Data.IAVertices, Data.IAPrimitives, Data.VSInvocations, Data.CInvocations,
                    Data.CPrimitives, Data.PSInvocations, Data.CSInvocations);
        }
        Hr = WaitForQuery(Context, Occlusion);
        ok(Hr == S_OK, "Wait for concurrent occlusion, pass %u: %#lx\n", Pass, Hr);
        if (Hr == S_OK)
        {
            Hr = Context->GetData(Occlusion, &Samples, sizeof(Samples), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK && (Pass == 0 ? Samples > 0 : Samples == (Rasterize ? BoundSamples : 0)),
                    "Concurrent occlusion, pass %u: %#lx, samples %I64u (with target %I64u)\n",
                    Pass, Hr, Samples, BoundSamples);
            if (Pass == 0)
                BoundSamples = Samples;
        }
    }
Cleanup:
    if (Raster) Context->ClearState();
    if (Occlusion) Occlusion->Release();
    if (Query) Query->Release();
    if (Raster) Raster->Release();
    if (Dsv) Dsv->Release();
    if (Depth) Depth->Release();
    if (View) View->Release();
    if (Texture) Texture->Release();
    if (Ps) Ps->Release();
    if (Vs) Vs->Release();
    if (PsCode) PsCode->Release();
    if (VsCode) VsCode->Release();
}

enum class QuerySuite { Ordering, HardwareStatistics, Predication };

static void TestPredicatedDispatch(ID3D11Device *Device, ID3D11DeviceContext *Context,
        ID3D11ComputeShader *Shader, ID3D11Buffer *Args)
{
    const D3D11_QUERY_DESC PredicateDesc = {D3D11_QUERY_OCCLUSION_PREDICATE, 0};
    const D3D11_QUERY_DESC StatsDesc = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
    ID3D11Predicate *Predicate = NULL;
    ID3D11Query *Stats = NULL;
    HRESULT Hr = Device->CreatePredicate(&PredicateDesc, &Predicate);
    ok(Hr == S_OK, "Create dispatch predicate: %#lx\n", Hr);
    Hr = Device->CreateQuery(&StatsDesc, &Stats);
    ok(Hr == S_OK, "Create predicated dispatch statistics: %#lx\n", Hr);
    if (Predicate && Stats)
    {
        Context->CSSetShader(Shader, NULL, 0);
        for (UINT pass = 0; pass < 4; ++pass)
        {
            const bool indirect = (pass & 2) != 0;
            const BOOL execute = (pass & 1) != 0;
            const UINT64 expected = execute ? (indirect ? 360 : 120) : 0;
            D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};

            Context->Begin(Predicate);
            Context->End(Predicate);
            Context->SetPredication(Predicate, execute);
            Context->Begin(Stats);
            if (indirect)
                Context->DispatchIndirect(Args, 2 * sizeof(UINT));
            else
                Context->Dispatch(2, 1, 1);
            Context->End(Stats);
            Context->SetPredication(NULL, FALSE);
            Hr = WaitForQuery(Context, Stats);
            if (Hr == S_OK)
                Hr = Context->GetData(Stats, &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK && Data.CSInvocations == expected,
                    "Predicated dispatch pass %u: %#lx, CSInvocations %I64u (expected %I64u)\n",
                    pass, Hr, Data.CSInvocations, expected);
        }
        Context->CSSetShader(NULL, NULL, 0);
    }
    if (Stats) Stats->Release();
    if (Predicate) Predicate->Release();
}

static void TestShaderQueries(ID3D11Device *Device, ID3D11DeviceContext *Context, QuerySuite Suite)
{
    if (Device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return;
    HMODULE Compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    auto Compile = Compiler ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(Compiler, "D3DCompile")) : NULL;
    if (!Compile)
    {
        skip("Shader compiler unavailable\n");
        if (Compiler) FreeLibrary(Compiler);
        return;
    }

    const bool Predication = Suite == QuerySuite::Predication;
    if (Predication)
        TestDrawQueries(Device, Context, Compile, false);
    const bool Hardware = Suite == QuerySuite::HardwareStatistics;
    static const char Source[] = "[numthreads(3,4,5)] void main() {}";
    ID3DBlob *Code = NULL;
    HRESULT Hr = Compile(Source, sizeof(Source) - 1, NULL, NULL, NULL, "main", "cs_5_0", 0, 0, &Code, NULL);
    ok(Hr == S_OK, "Compile compute statistics shader: %#lx\n", Hr);
    ID3D11ComputeShader *Shader = NULL;
    if (Code)
    {
        Hr = Device->CreateComputeShader(Code->GetBufferPointer(), Code->GetBufferSize(), NULL, &Shader);
        ok(Hr == S_OK, "Create compute statistics shader: %#lx\n", Hr);
        Code->Release();
    }
    if (Hardware)
        TestDrawQueries(Device, Context, Compile, true);
    FreeLibrary(Compiler);
    if (!Shader) return;

    ID3D11Buffer *Args = NULL;
    if (Hardware || Predication)
    {
        const UINT Words[] = {0, 0, 2, 1, 3, 0, 2, 0, 3};
        const D3D11_BUFFER_DESC BufferDesc = {sizeof(Words), D3D11_USAGE_DEFAULT, 0, 0,
            D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, 0};
        const D3D11_SUBRESOURCE_DATA Initial = {Words, 0, 0};
        Hr = Device->CreateBuffer(&BufferDesc, &Initial, &Args);
        ok(Hr == S_OK, "Create indirect dispatch arguments: %#lx\n", Hr);
        if (FAILED(Hr))
        {
            Shader->Release();
            return;
        }
        if (Predication)
        {
            TestPredicatedDispatch(Device, Context, Shader, Args);
            Args->Release();
            Shader->Release();
            return;
        }
    }

    const D3D11_QUERY_DESC Desc = {D3D11_QUERY_PIPELINE_STATISTICS, 0};
    ID3D11Query *Queries[2] = {};
    for (auto &Query : Queries)
    {
        Hr = Device->CreateQuery(&Desc, &Query);
        ok(Hr == S_OK, "Create compute statistics query: %#lx\n", Hr);
    }
    if (Queries[0] && Queries[1])
    {
        Context->CSSetShader(Shader, NULL, 0);
        Context->Dispatch(1, 1, 1);
        Context->Begin(Queries[0]);
        Context->Dispatch(2, 1, 1);
        Context->Begin(Queries[1]);
        Context->Dispatch(0, 1, 1);
        if (Hardware)
        {
            for (UINT i = 0; i < 24; ++i)
                Context->DispatchIndirect(Args, 2 * sizeof(UINT));
            Context->DispatchIndirect(Args, 6 * sizeof(UINT));
        }
        else
            Context->Dispatch(1, 2, 3);
        Context->End(Queries[1]);
        Context->End(Queries[0]);
        Context->Dispatch(1, 1, 1);
        Context->CSSetShader(NULL, NULL, 0);
        Context->Flush();
        const UINT64 Inner = Hardware ? 24 * 360 : 360;
        const UINT64 Expected[] = {120 + Inner, Inner};
        for (UINT i = 0; i < ARRAYSIZE(Queries); ++i)
        {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};
            Hr = WaitForQuery(Context, Queries[i]);
            ok(Hr == S_OK, "Compute statistics query %u did not complete: %#lx\n", i, Hr);
            if (Hr != S_OK) continue;
            Hr = Context->GetData(Queries[i], &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            ok(Hr == S_OK, "Compute statistics query %u: %#lx\n", i, Hr);
            if (Hr == S_OK)
                ok(Data.CSInvocations == Expected[i], "Query %u CSInvocations: %I64u, expected %I64u\n",
                   i, Data.CSInvocations, Expected[i]);
        }
        if (Hardware)
        {
            D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};
            Data.CSInvocations = ~0ULL;
            Context->Begin(Queries[0]);
            Context->End(Queries[0]);
            Hr = WaitForQuery(Context, Queries[0]);
            ok(Hr == S_OK, "Reused empty statistics query did not complete: %#lx\n", Hr);
            if (Hr == S_OK)
            {
                Hr = Context->GetData(Queries[0], &Data, sizeof(Data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
                ok(Hr == S_OK && Data.CSInvocations == 0,
                        "Reused empty statistics query: %#lx, CSInvocations %I64u\n", Hr, Data.CSInvocations);
            }
        }
    }
    for (auto *Query : Queries)
        if (Query) Query->Release();
    if (Args) Args->Release();
    Shader->Release();
}

static void RunQuerySuite(QuerySuite Suite)
{
    typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE,
        UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
        D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
    HMODULE Module = LoadLibraryW(L"d3d11.dll");
    CREATE_DEVICE Create;
    ID3D11Device *Device = NULL;
    ID3D11DeviceContext *Context = NULL;
    HRESULT Hr;
    WCHAR Enable[2];
    const bool RequireGpu = Suite == QuerySuite::Ordering &&
        GetEnvironmentVariableW(L"LIBERNT_PS4_D3D11_TIMESTAMP", Enable, ARRAYSIZE(Enable)) == 1 &&
        Enable[0] == L'1';

    if (!Module)
    {
        if (RequireGpu) ok(false, "d3d11.dll is required for the PS4 GPU timestamp probe\n");
        else skip("d3d11.dll is unavailable\n");
        return;
    }
    Create = reinterpret_cast<CREATE_DEVICE>(GetProcAddress(Module, "D3D11CreateDevice"));
    if (!Create)
    {
        if (RequireGpu) ok(false, "D3D11CreateDevice is required for the PS4 GPU timestamp probe\n");
        else skip("D3D11CreateDevice is unavailable\n");
        FreeLibrary(Module);
        return;
    }
    Hr = Create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &Device, NULL, &Context);
    if (FAILED(Hr))
    {
        if (RequireGpu) ok(false, "Hardware D3D11 required for the PS4 GPU timestamp probe: %#lx\n", Hr);
        else skip("Hardware D3D11 unavailable: %#lx\n", Hr);
        FreeLibrary(Module);
        return;
    }

    HMODULE Ps4Umd = GetModuleHandleA("ps4d3d11.dll");
    char UmdPath[MAX_PATH];
    if (Ps4Umd && GetModuleFileNameA(Ps4Umd, UmdPath, ARRAYSIZE(UmdPath)))
        trace("PS4 UMD: %s\n", UmdPath);

    if (Suite == QuerySuite::Ordering)
    {
        TestNeverStarted(Device, Context);
        TestEndWithoutBegin(Device, Context);
        TestBeginTwice(Device, Context);
        TestBeginBoundPredicate(Device, Context);
        TestEventBatches(Device, Context);
        TestTimingAndStatisticsBatches(Device, Context);
        UINT ExpectedGpuHz = 0;
        if (RequireGpu && !Ps4Umd)
            ok(false, "The PS4 UMD is not loaded for the GPU timestamp probe\n");
        else if (!RequireGpu || ReadPs4TimestampFrequency(Device, &ExpectedGpuHz))
            TestTimestampContinuity(Device, Context, RequireGpu, ExpectedGpuHz);
    }
    TestShaderQueries(Device, Context, Suite);

    Context->Release();
    Device->Release();
    FreeLibrary(Module);
}

START_TEST(query_order)
{
    RunQuerySuite(QuerySuite::Ordering);
}

START_TEST(pipeline_stats_hardware)
{
    RunQuerySuite(QuerySuite::HardwareStatistics);
}

START_TEST(query_predication)
{
    RunQuerySuite(QuerySuite::Predication);
}
