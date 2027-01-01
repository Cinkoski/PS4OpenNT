/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Results of queries, and predication of every command that Direct3D predicates
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "test.h"

static const char FullVs[] =
    "float4 main(uint i : SV_VertexID) : SV_Position {\n"
    "  i %= 3; return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0.5, 1); }\n";
static const char OnePs[] = "float4 main() : SV_Target { return 1; }\n";

/* Targets of 32 x 32 pixels and a pipeline whose 3 vertices cover the viewport. */
static void Pipeline(Test &T)
{
    T.Targets(32, 32);
    T.Vs(FullVs);
    T.Ps(OnePs);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

/* Draw Size x Size pixels. */
static void Square(Test &T, UINT Size)
{
    T.Viewport(0, 0, (float)Size, (float)Size);
    T.Draw(3);
}

/* ------------------------------------------------------- event and time -- */

static void Event(Test &T)
{
    ID3D11Query *Query = T.Query(D3D11_QUERY_EVENT);

    Pipeline(T);
    if (T.Bad())
        return;
    for (UINT i = 0; i < 3; ++i)
    {
        BOOL Done = 0x55;

        Square(T, 32);
        T.Ctx->End(Query);
        if (!T.Data(Query, &Done, sizeof(Done)))
            return;
        if (Done != TRUE)
            T.Fail("result %d of event %u, expected TRUE", Done, i);
        if (T.Ctx->GetData(Query, NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
            T.Fail("event %u is not complete any more", i);
    }
}

/* False if the clock was disjoint, so that the application must not use the values. */
static bool PauseBetweenTimestamps(Test &T)
{
    ID3D11Query *Disjoint = T.Query(D3D11_QUERY_TIMESTAMP_DISJOINT), *Stamps[3] = {};
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT Info = {};
    UINT64 Values[3] = {};

    for (UINT i = 0; i < 3; ++i)
        Stamps[i] = T.Query(D3D11_QUERY_TIMESTAMP);
    if (T.Bad())
        return true;
    T.Ctx->Begin(Disjoint);
    T.Ctx->End(Stamps[0]);
    Square(T, 32);
    T.Ctx->End(Stamps[1]);
    if (!T.WaitIdle())
        return true;
    Sleep(100);
    T.Ctx->End(Stamps[2]);
    T.Ctx->End(Disjoint);
    if (!T.Data(Disjoint, &Info, sizeof(Info)))
        return true;
    for (UINT i = 0; i < 3; ++i)
        if (!T.Data(Stamps[i], &Values[i], sizeof(Values[i])))
            return true;
    Print("  timestamps %I64u %I64u %I64u, %I64u Hz, disjoint %d", Values[0], Values[1], Values[2],
          Info.Frequency, Info.Disjoint);
    if (Info.Disjoint)
        return false;
    if (!Info.Frequency || Values[0] > Values[1] || Values[1] > Values[2])
    {
        T.Fail("timestamps %I64u %I64u %I64u at %I64u Hz", Values[0], Values[1], Values[2], Info.Frequency);
        return true;
    }
    const double Seconds = (double)(Values[2] - Values[1]) / (double)Info.Frequency;
    if (Seconds < 0.08 || Seconds > 5)
        T.Fail("%u us between two timestamps that are at least 100 ms apart", (UINT)(Seconds * 1e6));
    return true;
}

static void Timestamps(Test &T)
{
    Pipeline(T);
    for (UINT i = 0; i < 3; ++i)
        if (PauseBetweenTimestamps(T))
            return;
    T.Fail("the clock was disjoint three times in a row, as after a reset of the GPU");
}

/* Tell if the driver ran its timestamp probe at this start. It writes a new log at each one. */
static bool TimestampProbeRan(Test &T)
{
    char Path[MAX_PATH + 16] = "";
    LARGE_INTEGER Size = {};
    DWORD Read = 0;
    bool Ran = false;

    GetEnvironmentVariableA("SystemRoot", Path, MAX_PATH);
    strcat(Path, "\\ps4gpu.log");
    HANDLE File = CreateFileA(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Print("  cannot read %s (error %lu)", Path, GetLastError());
        return false;
    }
    /* The probes run at the start. */
    GetFileSizeEx(File, &Size);
    const DWORD Bytes = Size.QuadPart > 16 << 20 ? 16 << 20 : (DWORD)Size.QuadPart;
    char *Text = (char *)T.Memory(Bytes + 1);
    if (Text && ReadFile(File, Text, Bytes, &Read, NULL))
        for (char *Line = strtok(Text, "\r\n"); Line != NULL; Line = strtok(NULL, "\r\n"))
            if (strstr(Line, "GFX7 timestamp"))
            {
                Print("  %.200s", Line);
                Ran = Ran || strstr(Line, "timestamp probe status=") != NULL;
            }
    CloseHandle(File);
    return Ran;
}

static UINT64 CpuClock(void)
{
    LARGE_INTEGER Now;

    QueryPerformanceCounter(&Now);
    return Now.QuadPart;
}

/* The values come from the GPU, and their frequency is right. */
static void GpuTimestamps(Test &T)
{
    enum { PAUSE = 500 };
    LARGE_INTEGER CpuHz;
    UINT64 Values[2] = {}, Before[2], After[2];
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT Info = {};

    QueryPerformanceFrequency(&CpuHz);
    if (KnowsGpuTimestampHz && GpuTimestampHz == 0)
    {
        if (TimestampProbeRan(T))
            T.Fail("the timestamp probe ran, but timestamps still come from the clock of the CPU");
        else
            T.Skip("driver gate off: GfxTimestampProbe (timestamps come from the clock of the CPU)");
        return;
    }
    if (!KnowsGpuTimestampHz && GetModuleHandleA("ps4d3d11.dll") != NULL)
    {
        T.Fail("the driver does not tell where its timestamps come from");
        return;
    }
    Pipeline(T);
    ID3D11Query *Disjoint = T.Query(D3D11_QUERY_TIMESTAMP_DISJOINT);
    ID3D11Query *Stamps[2] = {T.Query(D3D11_QUERY_TIMESTAMP), T.Query(D3D11_QUERY_TIMESTAMP)};
    if (T.Bad())
        return;
    T.Ctx->Begin(Disjoint);
    for (UINT i = 0; i < 2; ++i)
    {
        if (i)
            Sleep(PAUSE);
        Before[i] = CpuClock();
        Square(T, 32);
        T.Ctx->End(Stamps[i]);
        if (!T.Data(Stamps[i], &Values[i], sizeof(Values[i])))
            return;
        After[i] = CpuClock();
    }
    T.Ctx->End(Disjoint);
    if (!T.Data(Disjoint, &Info, sizeof(Info)))
        return;
    /* The pause lies between the inner and the outer CPU times. */
    const double Shortest = (double)(Before[1] - After[0]) / (double)CpuHz.QuadPart;
    const double Longest = (double)(After[1] - Before[0]) / (double)CpuHz.QuadPart;
    const double Seconds = Info.Frequency ? (double)(Values[1] - Values[0]) / (double)Info.Frequency : 0;
    Print("  %I64u ticks at %I64u Hz, %u us; CPU clock at %I64u Hz, %u to %u us", Values[1] - Values[0], Info.Frequency,
          (UINT)(Seconds * 1e6), (UINT64)CpuHz.QuadPart, (UINT)(Shortest * 1e6), (UINT)(Longest * 1e6));
    if (Info.Disjoint)
        T.Fail("the clock is disjoint without a reset of the GPU");
    if (KnowsGpuTimestampHz && Info.Frequency != GpuTimestampHz)
        T.Fail("the frequency is %I64u Hz, but the driver measured %u Hz", Info.Frequency, GpuTimestampHz);
    if (KnowsGpuTimestampHz && Values[0] >= Before[0] && Values[0] <= After[0] && Values[1] >= Before[1] &&
        Values[1] <= After[1])
        T.Fail("the values are those of the CPU clock");
    /* The driver allows itself an error of 0.25%. */
    if (Values[1] <= Values[0] || Seconds < Shortest * 0.99 || Seconds > Longest * 1.01)
        T.Fail("%u us between two timestamps, the CPU clock says %u to %u us", (UINT)(Seconds * 1e6),
               (UINT)(Shortest * 1e6), (UINT)(Longest * 1e6));
}

/* ------------------------------------------------------------- counters -- */

static void ExpectSamples(Test &T, ID3D11Query *Query, const char *What, UINT Expected)
{
    UINT64 Samples = ~0ULL;

    if (T.Data(Query, &Samples, sizeof(Samples)) && Samples != Expected)
        T.Fail("%s: %I64u samples, expected %u", What, Samples, Expected);
}

static void Occlusion(Test &T)
{
    ID3D11Query *Outer = T.Query(D3D11_QUERY_OCCLUSION), *Inner = T.Query(D3D11_QUERY_OCCLUSION);
    ID3D11Query *Many = T.Query(D3D11_QUERY_OCCLUSION);
    const float Color[4] = {};
    D3D11_VIEWPORT Behind = {0, 0, 32, 32, 1, 1};

    Pipeline(T);
    ID3D11Texture2D *Depth = T.Texture(DXGI_FORMAT_D32_FLOAT, 32, 32, 1, D3D11_BIND_DEPTH_STENCIL);
    ID3D11DepthStencilView *DepthView = T.Dsv(Depth);
    ID3D11RenderTargetView *View = T.TargetView(0);
    if (T.Bad())
        return;
    T.Ctx->ClearDepthStencilView(DepthView, D3D11_CLEAR_DEPTH, 0.75f, 0);
    T.Ctx->OMSetRenderTargets(1, &View, DepthView);
    Square(T, 32);              /* Not counted. */

    /* Two queries overlap, a batch ends within them, and a clear counts nothing. */
    T.Ctx->ClearDepthStencilView(DepthView, D3D11_CLEAR_DEPTH, 0.75f, 0);
    T.Ctx->Begin(Outer);
    Square(T, 8);
    T.Ctx->Begin(Inner);
    T.Ctx->ClearRenderTargetView(View, Color);
    T.Viewport(16, 16, 4, 4);
    T.Draw(3);
    T.Ctx->Flush();
    T.Viewport(24, 24, 2, 2);
    T.Draw(3);
    T.Ctx->End(Outer);
    T.Viewport(28, 28, 1, 1);
    T.Draw(3);
    T.Ctx->RSSetViewports(1, &Behind);
    T.Draw(3);                  /* The depth test fails. */
    T.Ctx->End(Inner);
    Square(T, 32);
    ExpectSamples(T, Outer, "outer query", 64 + 16 + 4);
    ExpectSamples(T, Inner, "inner query", 16 + 4 + 1);

    /* The same query again, first without any draw. */
    if (T.Bad())
        return;
    T.Ctx->Begin(Outer);
    T.Ctx->End(Outer);
    ExpectSamples(T, Outer, "empty query", 0);

    T.Ctx->OMSetRenderTargets(1, &View, NULL);
    T.Viewport(0, 0, 2, 2);
    T.Ctx->Begin(Many);
    for (UINT i = 0; i < 1500; ++i)
        T.Draw(3);
    T.Ctx->End(Many);
    ExpectSamples(T, Many, "1500 draws", 1500 * 4);
}

static void Statistics(Test &T)
{
    ID3D11Query *Query = T.Query(D3D11_QUERY_PIPELINE_STATISTICS);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS Data;

    memset(&Data, 0x55, sizeof(Data));
    Pipeline(T);
    if (T.Bad())
        return;
    Square(T, 32);
    T.Ctx->Begin(Query);
    Square(T, 32);
    T.Ctx->Flush();
    T.Draw(9);
    T.Ctx->End(Query);
    Square(T, 32);
    if (!T.Data(Query, &Data, sizeof(Data)))
        return;
    /* A device may share vertex results, clip into more triangles and count helper pixels. */
    if (Data.IAVertices != 12 || Data.IAPrimitives != 4 || !Data.VSInvocations || Data.VSInvocations > 12 ||
        Data.GSInvocations || Data.GSPrimitives || Data.CInvocations != 4 || Data.CPrimitives < 4 ||
        Data.PSInvocations < 4 * 32 * 32 || Data.HSInvocations || Data.DSInvocations || Data.CSInvocations)
        T.Fail("IA %u vertices (12) %u primitives (4), VS %u (1 to 12), GS %u (0) %u (0), C %u (4) %u (4 or more), "
               "PS %u (4096 or more), HS %u (0), DS %u (0), CS %u (0)",
               (UINT)Data.IAVertices, (UINT)Data.IAPrimitives, (UINT)Data.VSInvocations, (UINT)Data.GSInvocations,
               (UINT)Data.GSPrimitives, (UINT)Data.CInvocations, (UINT)Data.CPrimitives, (UINT)Data.PSInvocations,
               (UINT)Data.HSInvocations, (UINT)Data.DSInvocations, (UINT)Data.CSInvocations);
}

static void GsStatistics(Test &T)
{
    static const UINT Values[] = {1, 2, 3, 4, 5, 6};
    ID3D11Query *Query = T.Query(D3D11_QUERY_PIPELINE_STATISTICS);
    D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", VsId);
    T.Vs(Code);
    T.Ids(Code, Values, 6);
    T.Gs("struct VO { uint id : ID; };\n"
         "[maxvertexcount(4)] void main(point VO v[1], inout PointStream<GO> s) {\n"
         "  for (uint k = 0; k < v[0].id % 4; ++k) {\n"
         "    GO o; o.p = Center(v[0].id, k); o.c = 1; s.Append(o); s.RestartStrip(); } }\n");
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return;
    T.Ctx->Begin(Query);
    T.Draw(6);
    T.Ctx->End(Query);
    if (!T.Data(Query, &Data, sizeof(Data)))
        return;
    /* 1 + 2 + 3 + 0 + 1 + 2 points */
    if (Data.IAVertices != 6 || Data.IAPrimitives != 6 || Data.GSInvocations != 6 || Data.GSPrimitives != 9 ||
        Data.CInvocations != 9 || Data.PSInvocations < 9)
        T.Fail("IA %u vertices (6) %u primitives (6), GS %u (6) %u primitives (9), C %u (9), PS %u (9 or more)",
               (UINT)Data.IAVertices, (UINT)Data.IAPrimitives, (UINT)Data.GSInvocations, (UINT)Data.GSPrimitives,
               (UINT)Data.CInvocations, (UINT)Data.PSInvocations);
}

/* A rasterized stream-output draw and a DrawAuto of its result, with other queries active. The
 * driver counts them in ordinary draws unless a process opts in to samples in their records.
 * Exact: also check the pipeline statistics. */
static void StreamOutputQueries(Test &T, bool Exact)
{
    static const UINT Values[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "ID", 0, 0, 1, 0}};
    static const char Source[] =
        "struct VO { float4 p : SV_Position; float4 c : COLOR; uint id : ID; };\n"
        "VO main(uint id : ID) { VO o; o.p = Center(id, ROW); o.c = Color(id, ROW, 7, 8); o.id = id; return o; }\n";
    static const D3D_SHADER_MACRO First[] = {{"ROW", "3"}, {}}, Second[] = {{"ROW", "9"}, {}};
    const UINT Stride = 4, Offset = 0;
    ID3D11Query *Samples = T.Query(D3D11_QUERY_OCCLUSION), *Visible = T.Query(D3D11_QUERY_OCCLUSION_PREDICATE);
    ID3D11Query *Counters = T.Query(D3D11_QUERY_PIPELINE_STATISTICS);
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT | D3D11_BIND_VERTEX_BUFFER, 64), *None = NULL;
    D3D11_QUERY_DATA_PIPELINE_STATISTICS Data = {};
    UINT64 Count = 0;
    BOOL Any = FALSE;

    T.Targets(32, 32);
    ID3DBlob *Code = T.Compile("vs_4_0", Source, First);
    ID3D11VertexShader *Again = T.Vs(T.Compile("vs_4_0", Source, Second));
    T.Vs(Code);
    T.Ids(Code, Values, 10);
    T.Gs(Code, Entry, 1, &Stride, 1);
    T.Ps(PsColor);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return;
    T.Ctx->SOSetTargets(1, &Buffer, &Offset);
    T.Ctx->Begin(Samples);
    T.Ctx->Begin(Visible);
    T.Ctx->Begin(Counters);
    T.Draw(10);
    T.Ctx->SOSetTargets(1, &None, &Offset);
    T.Ctx->GSSetShader(NULL, NULL, 0);
    T.Ctx->VSSetShader(Again, NULL, 0);
    T.Ctx->IASetVertexBuffers(0, 1, &Buffer, &Stride, &Offset);
    T.Ctx->DrawAuto();
    T.Ctx->End(Counters);
    T.Ctx->End(Visible);
    T.Ctx->End(Samples);
    Pixels Expected = T.Image();
    for (UINT i = 1; i <= 10; ++i)
    {
        Expected.At(i, 3) = PIXEL(i, 3, 7, 8);
        Expected.At(i, 9) = PIXEL(i, 9, 7, 8);
    }
    T.Expect(Expected);
    if (!T.Data(Samples, &Count, sizeof(Count)) || !T.Data(Visible, &Any, sizeof(Any)) ||
        !T.Data(Counters, &Data, sizeof(Data)))
        return;
    if (Any != TRUE || Count != 20)
        T.Fail("%I64u samples, expected 20; predicate %d, expected 1", Count, Any);
    else if (Exact && (Data.IAVertices != 20 || Data.IAPrimitives != 20 || Data.PSInvocations < 20))
        T.Fail("IA %u vertices (20) %u primitives (20), PS %u (20 or more)", (UINT)Data.IAVertices,
               (UINT)Data.IAPrimitives, (UINT)Data.PSInvocations);
}

static void UnsampledDraws(Test &T) { StreamOutputQueries(T, false); }
static void SampledDraws(Test &T) { StreamOutputQueries(T, true); }

/* ----------------------------------------------------------- predication -- */

/* Every destination starts with OLD, and each command writes NEW. */
#define OLD PIXEL(200, 100, 50, 25)
#define NEW PIXEL(10, 20, 30, 255)
#define COUNTER 7
#define SIZE 8
#define WORDS (SIZE * SIZE)

enum Operation
{
    DRAW, DRAW_INDEXED, CLEAR_COLOR, CLEAR_INTEGER, CLEAR_DEPTH, COPY_BUFFER, COPY_BYTES, COPY_TEXTURE,
    COPY_REGION, UPDATE_BUFFER, UPDATE_CONSTANTS, UPDATE_TEXTURE, GENERATE_MIPS, RESOLVE, MAP,
    GRAPHICS_COUNT,
    /* Feature level 11_0 */
    DISPATCH = GRAPHICS_COUNT, DISPATCH_INDIRECT, CLEAR_UAV_UINT, CLEAR_UAV_FLOAT, COPY_COUNT,
    OPERATION_COUNT
};
static const char *const OperationNames[OPERATION_COUNT] =
{
    "Draw", "DrawIndexed", "ClearRenderTargetView", "ClearRenderTargetView (integer)", "ClearDepthStencilView",
    "CopyResource (buffer)", "CopySubresourceRegion (buffer)", "CopyResource", "CopySubresourceRegion",
    "UpdateSubresource (buffer)", "UpdateSubresource (constants)", "UpdateSubresource", "GenerateMips",
    "ResolveSubresource", "Map", "Dispatch", "DispatchIndirect", "ClearUnorderedAccessViewUint",
    "ClearUnorderedAccessViewFloat", "CopyStructureCount",
};

/* What all rounds share. */
struct Tools
{
    ID3D11VertexShader *Vs;
    ID3D11PixelShader *NewPs;
    ID3D11ComputeShader *Cs;
    ID3D11Buffer *NewBuffer, *Indices, *Arguments;
    ID3D11Texture2D *NewTexture, *NewSamples;
    UINT NewWords[WORDS];
};

/* The object that one command writes. */
struct Destination
{
    ID3D11Resource *Resource;       /* NULL: the device lacks the command. */
    ID3D11View *View;
    ID3D11View *Depth;
    bool IsBuffer;
    UINT Columns, Rows, New;        /* The command changes that part to New. */
};

static const float NewColor[4] = {10 / 255.0f, 20 / 255.0f, 30 / 255.0f, 1};

static void MakeTools(Test &T, Tools &O, bool Compute)
{
    static const UINT Arguments[3] = {1, 1, 1};
    static const UINT16 Indices[4] = {0, 0, 1, 2};

    memset(&O, 0, sizeof(O));
    for (UINT i = 0; i < WORDS; ++i)
        O.NewWords[i] = NEW;
    if (Compute)
    {
        O.Cs = T.Cs("RWByteAddressBuffer B : register(u0);\n"
                    "[numthreads(64, 1, 1)] void main(uint i : SV_GroupIndex) { B.Store(i * 4, 0xff1e140a); }\n");
        O.Arguments = T.Buffer(0, Arguments, sizeof(Arguments), D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS);
        return;
    }
    O.NewPs = T.Ps("float4 main() : SV_Target { return Color(10, 20, 30, 255); }\n");
    O.NewBuffer = T.Buffer(D3D11_BIND_VERTEX_BUFFER, O.NewWords, sizeof(O.NewWords));
    O.Indices = T.Buffer(D3D11_BIND_INDEX_BUFFER, Indices, sizeof(Indices));
    O.NewTexture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 1, D3D11_BIND_SHADER_RESOURCE, O.NewWords, SIZE * 4);

    UINT Levels = 0;
    if (T.Bad() || FAILED(T.Dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, 4, &Levels)) || !Levels)
    {
        Print("  no 4x MSAA: ResolveSubresource is not tested");
        return;
    }
    const D3D11_TEXTURE2D_DESC Desc =
        {SIZE, SIZE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {4, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    if (!T.Check(T.Dev->CreateTexture2D(&Desc, NULL, &O.NewSamples), "CreateTexture2D (4x)"))
        return;
    T.Own(O.NewSamples);
    ID3D11RenderTargetView *View = NULL;
    if (!T.Check(T.Dev->CreateRenderTargetView(O.NewSamples, NULL, &View), "CreateRenderTargetView (4x)"))
        return;
    T.Own(View);
    T.Ctx->ClearRenderTargetView(View, NewColor);
}

static Destination MakeDestination(Test &T, UINT Operation, const Tools &O)
{
    Destination D = {NULL, NULL, NULL, false, SIZE, SIZE, NEW};
    UINT Old[WORDS];

    for (UINT i = 0; i < WORDS; ++i)
        Old[i] = OLD;
    switch (Operation)
    {
        case DRAW: case DRAW_INDEXED: case CLEAR_COLOR: case CLEAR_INTEGER: case CLEAR_DEPTH:
        {
            ID3D11Texture2D *Texture =
                T.Texture(Operation == CLEAR_INTEGER ? DXGI_FORMAT_R8G8B8A8_UINT : DXGI_FORMAT_R8G8B8A8_UNORM,
                          SIZE, SIZE, 1, D3D11_BIND_RENDER_TARGET, Old, SIZE * 4);
            D.Resource = Texture;
            D.View = T.Rtv(Texture);
            if (Operation != CLEAR_DEPTH)
                break;
            ID3D11DepthStencilView *Depth =
                T.Dsv(T.Texture(DXGI_FORMAT_D32_FLOAT, SIZE, SIZE, 1, D3D11_BIND_DEPTH_STENCIL));
            D.Depth = Depth;
            if (!T.Bad())
                T.Ctx->ClearDepthStencilView(Depth, D3D11_CLEAR_DEPTH, 0.25f, 0);
            break;
        }
        case COPY_REGION: case UPDATE_TEXTURE:
            D.Columns = 4;
        case COPY_TEXTURE: case RESOLVE:
            if (Operation != RESOLVE || O.NewSamples)
                D.Resource = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 1,
                                       D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, Old, SIZE * 4);
            break;
        case GENERATE_MIPS:
        {
            const D3D11_SUBRESOURCE_DATA Data[2] = {{O.NewWords, SIZE * 4, 0}, {Old, SIZE * 4, 0}};
            D.Resource = T.Mips(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 2, 1,
                                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
                                D3D11_RESOURCE_MISC_GENERATE_MIPS, Data);
            D.View = T.Srv(D.Resource);
            break;
        }
        case MAP:
        {
            const D3D11_BUFFER_DESC Desc = {sizeof(Old), D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER,
                                            D3D11_CPU_ACCESS_WRITE, 0, 0};
            const D3D11_SUBRESOURCE_DATA Data = {Old, 0, 0};
            ID3D11Buffer *Buffer = NULL;
            D.IsBuffer = true;
            if (T.Bad() || !T.Check(T.Dev->CreateBuffer(&Desc, &Data, &Buffer), "CreateBuffer (dynamic)"))
                break;
            T.Own(Buffer);
            D.Resource = Buffer;
            break;
        }
        case DISPATCH: case DISPATCH_INDIRECT:
        {
            ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Old, sizeof(Old),
                                            D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS);
            D.IsBuffer = true;
            D.Resource = Buffer;
            D.View = T.BufferUav(Buffer, DXGI_FORMAT_R32_TYPELESS, WORDS, D3D11_BUFFER_UAV_FLAG_RAW);
            break;
        }
        case CLEAR_UAV_UINT: case CLEAR_UAV_FLOAT:
        {
            ID3D11Buffer *Buffer = T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Old, sizeof(Old));
            D.IsBuffer = true;
            D.Resource = Buffer;
            D.View = T.BufferUav(Buffer, Operation == CLEAR_UAV_UINT ? DXGI_FORMAT_R32_UINT :
                                                                       DXGI_FORMAT_R8G8B8A8_UNORM, WORDS);
            break;
        }
        case COPY_COUNT:
            D.View = T.BufferUav(T.Buffer(D3D11_BIND_UNORDERED_ACCESS, Old, sizeof(Old),
                                          D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4),
                                 DXGI_FORMAT_UNKNOWN, WORDS, D3D11_BUFFER_UAV_FLAG_COUNTER);
            D.Columns = D.Rows = 1;
            D.New = COUNTER;
        default:
            D.IsBuffer = true;
            D.Resource = T.Buffer(Operation == UPDATE_CONSTANTS ? D3D11_BIND_CONSTANT_BUFFER : D3D11_BIND_VERTEX_BUFFER,
                                  Old, sizeof(Old));
            break;
    }
    return D;
}

static void BindDraw(ID3D11DeviceContext *Ctx, const Tools &O, ID3D11View *Color, ID3D11View *Depth)
{
    const D3D11_VIEWPORT Viewport = {0, 0, SIZE, SIZE, 0, 1};
    ID3D11RenderTargetView *View = (ID3D11RenderTargetView *)Color;

    Ctx->IASetInputLayout(NULL);
    Ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    Ctx->IASetIndexBuffer(O.Indices, DXGI_FORMAT_R16_UINT, 0);
    Ctx->VSSetShader(O.Vs, NULL, 0);
    Ctx->GSSetShader(NULL, NULL, 0);
    Ctx->PSSetShader(O.NewPs, NULL, 0);
    Ctx->RSSetViewports(1, &Viewport);
    Ctx->OMSetRenderTargets(1, &View, (ID3D11DepthStencilView *)Depth);
}

static void Operate(ID3D11DeviceContext *Ctx, UINT Operation, const Tools &O, const Destination &D)
{
    const D3D11_BOX Left = {0, 0, 0, 4, SIZE, 1}, Bytes = {0, 0, 0, sizeof(O.NewWords), 1, 1};
    const UINT Words[4] = {NEW, NEW, NEW, NEW}, KeepCount = ~0U, Count = COUNTER;
    ID3D11UnorderedAccessView *Uav = (ID3D11UnorderedAccessView *)D.View, *NoUav = NULL;
    ID3D11Buffer *Buffer = (ID3D11Buffer *)D.Resource;
    D3D11_MAPPED_SUBRESOURCE Mapped;

    switch (Operation)
    {
        case DRAW:
            BindDraw(Ctx, O, D.View, NULL);
            Ctx->Draw(3, 0);
            break;
        case DRAW_INDEXED:
            BindDraw(Ctx, O, D.View, NULL);
            Ctx->DrawIndexed(3, 1, 0);
            break;
        case CLEAR_COLOR:
            Ctx->ClearRenderTargetView((ID3D11RenderTargetView *)D.View, NewColor);
            break;
        case CLEAR_INTEGER:
        {
            const float Integers[4] = {10, 20, 30, 255};
            Ctx->ClearRenderTargetView((ID3D11RenderTargetView *)D.View, Integers);
            break;
        }
        case CLEAR_DEPTH:
            Ctx->ClearDepthStencilView((ID3D11DepthStencilView *)D.Depth, D3D11_CLEAR_DEPTH, 0.75f, 0);
            break;
        case COPY_BUFFER:
            Ctx->CopyResource(D.Resource, O.NewBuffer);
            break;
        case COPY_BYTES:
            Ctx->CopySubresourceRegion(D.Resource, 0, 0, 0, 0, O.NewBuffer, 0, &Bytes);
            break;
        case COPY_TEXTURE:
            Ctx->CopyResource(D.Resource, O.NewTexture);
            break;
        case COPY_REGION:
            Ctx->CopySubresourceRegion(D.Resource, 0, 0, 0, 0, O.NewTexture, 0, &Left);
            break;
        case UPDATE_BUFFER: case UPDATE_CONSTANTS:
            Ctx->UpdateSubresource(D.Resource, 0, NULL, O.NewWords, 0, 0);
            break;
        case UPDATE_TEXTURE:
            Ctx->UpdateSubresource(D.Resource, 0, &Left, O.NewWords, SIZE * 4, 0);
            break;
        case GENERATE_MIPS:
            Ctx->GenerateMips((ID3D11ShaderResourceView *)D.View);
            break;
        case RESOLVE:
            Ctx->ResolveSubresource(D.Resource, 0, O.NewSamples, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
            break;
        case MAP:
            if (SUCCEEDED(Ctx->Map(D.Resource, 0, D3D11_MAP_WRITE_DISCARD, 0, &Mapped)))
            {
                memcpy(Mapped.pData, O.NewWords, sizeof(O.NewWords));
                Ctx->Unmap(D.Resource, 0);
            }
            break;
        case DISPATCH: case DISPATCH_INDIRECT:
            Ctx->CSSetShader(O.Cs, NULL, 0);
            Ctx->CSSetUnorderedAccessViews(0, 1, &Uav, &KeepCount);
            if (Operation == DISPATCH)
                Ctx->Dispatch(1, 1, 1);
            else
                Ctx->DispatchIndirect(O.Arguments, 0);
            Ctx->CSSetUnorderedAccessViews(0, 1, &NoUav, &KeepCount);
            break;
        case CLEAR_UAV_UINT:
            Ctx->ClearUnorderedAccessViewUint(Uav, Words);
            break;
        case CLEAR_UAV_FLOAT:
            Ctx->ClearUnorderedAccessViewFloat(Uav, NewColor);
            break;
        case COPY_COUNT:
            Ctx->CSSetUnorderedAccessViews(0, 1, &Uav, &Count);
            Ctx->CopyStructureCount(Buffer, 0, Uav);
            Ctx->CSSetUnorderedAccessViews(0, 1, &NoUav, &KeepCount);
            break;
    }
}

enum Decider { OCCLUSION, HINT, OVERFLOWED };

/* Issue a predicate with that result. */
static ID3D11Predicate *MakePredicate(Test &T, const Tools &O, Decider By, bool Result)
{
    const D3D11_QUERY_DESC Desc =
        {By == OVERFLOWED ? D3D11_QUERY_SO_OVERFLOW_PREDICATE : D3D11_QUERY_OCCLUSION_PREDICATE,
         By == HINT ? (UINT)D3D11_QUERY_MISC_PREDICATEHINT : 0U};
    ID3D11Predicate *Predicate = NULL;

    if (T.Bad() || !T.Check(T.Dev->CreatePredicate(&Desc, &Predicate), "CreatePredicate"))
        return NULL;
    T.Own(Predicate);
    if (By != OVERFLOWED)
    {
        ID3D11Texture2D *Texture = T.Texture(DXGI_FORMAT_R8G8B8A8_UNORM, SIZE, SIZE, 1, D3D11_BIND_RENDER_TARGET);
        ID3D11RenderTargetView *View = T.Rtv(Texture);
        ID3D11PixelShader *Hidden =
            T.Ps("float4 main(float4 p : SV_Position) : SV_Target { if (p.x > 0) discard; return 1; }\n");
        if (T.Bad())
            return NULL;
        BindDraw(T.Ctx, O, View, NULL);
        if (!Result)
            T.Ctx->PSSetShader(Hidden, NULL, 0);
        T.Ctx->Begin(Predicate);
        T.Ctx->Draw(3, 0);
        T.Ctx->End(Predicate);
        return Predicate;
    }

    static const D3D11_SO_DECLARATION_ENTRY Entry[] = {{0, "ID", 0, 0, 1, 0}};
    static const UINT Values[] = {1, 2, 3, 4};
    const UINT Stride = 4, Offset = 0;
    ID3D11Buffer *Buffer = T.FilledBuffer(D3D11_BIND_STREAM_OUTPUT, Result ? 8 : 32), *None = NULL;
    ID3DBlob *Code = T.Compile("vs_4_0", VsId);
    T.Vs(Code);
    T.Ids(Code, Values, 4);
    T.Gs(Code, Entry, 1, &Stride, 1);
    T.Topology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    if (T.Bad())
        return NULL;
    T.Ctx->PSSetShader(NULL, NULL, 0);
    T.Ctx->SOSetTargets(1, &Buffer, &Offset);
    T.Ctx->Begin(Predicate);
    T.Draw(4);
    T.Ctx->End(Predicate);
    T.Ctx->SOSetTargets(1, &None, &Offset);
    T.Ctx->GSSetShader(NULL, NULL, 0);
    return Predicate;
}

/* Every command in five rounds: both results with both values, and no predicate. */
static void Commands(Test &T, Decider By, bool Deferred, bool Compute)
{
    static Tools O;
    static Destination Destinations[5][OPERATION_COUNT];
    const UINT First = Compute ? GRAPHICS_COUNT : 0, End = Compute ? OPERATION_COUNT : GRAPHICS_COUNT;
    ID3D11Predicate *Predicates[2] = {};
    ID3D11DeviceContext *Ctx = T.Ctx;
    UINT Failed = 0;

    T.W = T.H = SIZE;
    MakeTools(T, O, Compute);
    O.Vs = T.Vs(FullVs);
    for (UINT i = 0; i < 5; ++i)
        for (UINT Op = First; Op < End && !T.Bad(); ++Op)
            Destinations[i][Op] = MakeDestination(T, Op, O);
    for (UINT i = 0; i < 2; ++i)
        Predicates[i] = MakePredicate(T, O, By, i != 0);
    if (T.Bad() || (Deferred && !T.Check(T.Dev->CreateDeferredContext(0, &Ctx), "CreateDeferredContext")))
        return;
    if (Deferred)
        T.Own(Ctx);
    if (Compute)
        T.Ctx->OMSetRenderTargets(0, NULL, NULL);
    for (UINT i = 0; i < 5; ++i)
    {
        /* Skipped when the result is the given value. */
        Ctx->SetPredication(i == 4 ? NULL : Predicates[i >> 1], i == 4 ? TRUE : i & 1);
        for (UINT Op = First; Op < End; ++Op)
            if (Destinations[i][Op].Resource)
                Operate(Ctx, Op, O, Destinations[i][Op]);
    }
    Ctx->SetPredication(NULL, FALSE);
    if (Deferred)
    {
        ID3D11CommandList *List = NULL;
        if (!T.Check(Ctx->FinishCommandList(FALSE, &List), "FinishCommandList"))
            return;
        T.Own(List);
        T.Ctx->ExecuteCommandList(List, FALSE);
    }
    for (UINT Op = First; Op < End; ++Op)
    {
        char Text[256] = "";

        for (UINT i = 0; i < 5; ++i)
        {
            static const char *const Rounds[5] =
                {"result 0 value 0", "result 0 value 1", "result 1 value 0", "result 1 value 1", "no predicate"};
            const Destination &D = Destinations[i][Op];
            const bool Runs = i == 4 || Op == MAP || (i >> 1) != (i & 1);
            const UINT Size = Op == GENERATE_MIPS ? SIZE / 2 : SIZE;
            UINT Changed = 0, Wrong = 0;

            if (!D.Resource)
                continue;
            if (Op == CLEAR_DEPTH)
            {
                /* At 0.5 the triangle passes if the depth is 0.75 now. */
                BindDraw(T.Ctx, O, D.View, D.Depth);
                T.Ctx->Draw(3, 0);
            }
            const UINT *Got = D.IsBuffer ? T.ReadBuffer((ID3D11Buffer *)D.Resource, sizeof(O.NewWords)) :
                (const UINT *)T.ReadTexels(D.Resource, Op == GENERATE_MIPS, Size, Size, 1, 4);
            if (T.Bad())
                return;
            for (UINT w = 0; w < Size * Size; ++w)
            {
                const bool Inside = w % Size < D.Columns && w / Size < D.Rows;
                Changed += Inside && Got[w] == D.New;
                Wrong += Got[w] != OLD && !(Inside && Got[w] == D.New);
            }
            const UINT All = (D.Columns < Size ? D.Columns : Size) * (D.Rows < Size ? D.Rows : Size);
            const bool Ran = Changed == All && !Wrong, Skipped = !Changed && !Wrong;
            /* A hint does not oblige the device to skip anything. */
            if ((Runs && Ran) || (!Runs && (Skipped || (By == HINT && Ran))))
                continue;
            const size_t Length = strlen(Text);
            _snprintf(Text + Length, sizeof(Text) - Length - 1, "%s%s with %s", Length ? ", " : "",
                      Ran ? "ran" : Skipped ? "did not run" : "wrote wrong data", Rounds[i]);
        }
        if (Text[0])
            Print("  %s: %s", OperationNames[Op], Text);
        Failed += Text[0] != 0;
    }
    if (Failed)
        T.Fail("%u of %u commands wrong, see the lines above", Failed, End - First);
    /* D3D returns no data of a hint. */
    for (UINT i = 0; i < 2 && By != HINT && !T.Bad(); ++i)
    {
        BOOL Result = 0x55;
        if (T.Data(Predicates[i], &Result, sizeof(Result)) && Result != (BOOL)i)
            T.Fail("predicate returned %d, expected %u", Result, i);
    }
}

template <Decider By, bool Deferred> static void Predicated(Test &T) { Commands(T, By, Deferred, false); }
void PredicatedCompute(Test &T) { Commands(T, OCCLUSION, false, true); }

/* A result that comes from an earlier batch, and a predicate that stays bound over queries. */
static void Rebound(Test &T)
{
    static Tools O;
    ID3D11Query *Query = T.Query(D3D11_QUERY_OCCLUSION);
    ID3D11Predicate *Predicates[2] = {};

    Pipeline(T);
    O.Vs = T.Vs(FullVs);
    O.NewPs = T.Ps("float4 main() : SV_Target { return Color(10, 20, 30, 255); }\n");
    for (UINT i = 0; i < 2; ++i)
        Predicates[i] = MakePredicate(T, O, OCCLUSION, i != 0);
    if (!T.WaitIdle())
        return;
    ID3D11RenderTargetView *View = T.TargetView(0);
    BindDraw(T.Ctx, O, View, NULL);
    for (UINT i = 0; i < 2; ++i)
    {
        T.Ctx->SetPredication(Predicates[i], FALSE);
        T.Viewport((float)(i * 8), 0, 8, 8);
        T.Draw(3);
        T.Ctx->Flush();
        T.Ctx->Begin(Query);
        T.Viewport((float)(i * 8), 8, 8, 8);
        T.Draw(3);
        T.Ctx->End(Query);
        T.Viewport((float)(i * 8), 16, 8, 8);
        T.Draw(3);
    }
    T.Ctx->SetPredication(NULL, FALSE);
    ExpectSamples(T, Query, "query with a predicate bound", 64);
    Pixels Expected = T.Image();
    Expected.Rect(8, 0, 8, 24, PIXEL(10, 20, 30, 255));
    T.Expect(Expected);
}

const Case QueryCases[] =
{
    {"query_event", 0, Event, "event query completes, three times"},
    {"query_timestamps", 0, Timestamps, "TIMESTAMP and TIMESTAMP_DISJOINT around a draw and a pause of 100 ms"},
    /* Without a gate bit, since gpu-session.py has to see the skip: the probe is a registry value. */
    {"query_timestamps_gpu", 0, GpuTimestamps, "timestamps come from the clock of the GPU and match a pause of 500 ms"},
    {"query_occlusion", 0, Occlusion, "exact sample counts of overlapping, empty and long queries"},
    {"query_statistics", GATE_STATISTICS, Statistics, "pipeline statistics of Direct3D 10 stages"},
    {"query_statistics_gs", GATE_STATISTICS | GS, GsStatistics, "same with a geometry shader"},
    {"query_so_draws", SOGS | GATE_DRAW_AUTO, UnsampledDraws, "other queries do not stop stream output and DrawAuto"},
    {"query_so_draws_counted", SOGS | GATE_DRAW_AUTO | GATE_STATISTICS | OPT_IN, SampledDraws, "same, sampled in the stream-output and DrawAuto records"},
    {"predicate_commands", 0, Predicated<OCCLUSION, false>, "occlusion predicate and draws, clears, copies, updates, mips, resolves"},
    {"predicate_commands_gpu", GATE_PREDICATE | OPT_IN, Predicated<OCCLUSION, false>, "same, the GPU decides about all of them"},
    {"predicate_hint", 0, Predicated<HINT, false>, "same with PREDICATEHINT, which may run any command"},
    {"predicate_deferred", 0, Predicated<OCCLUSION, true>, "same in a command list"},
    {"predicate_overflow", SOGS | GATE_SO_STATS, Predicated<OVERFLOWED, false>, "same with SO_OVERFLOW_PREDICATE"},
    {"predicate_rebound", 0, Rebound, "predicate of an earlier batch, bound over another query"},
};
const UINT QueryCaseCount = ARRAYSIZE(QueryCases);
