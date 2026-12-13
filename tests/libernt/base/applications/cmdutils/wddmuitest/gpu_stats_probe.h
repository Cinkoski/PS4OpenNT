/* SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Ahmed ARIF <arif193@gmail.com>
 */

/* GPU engine counters through the same public KMT queries used by Task Manager. */
#pragma once

#include <ps4/ps4gpu_uapi.h>

typedef LONG (APIENTRY *GPU_STATS_ESCAPE)(const D3DKMT_ESCAPE *);

#define PS4_ACTIVITY_KNOWN_MASK \
    (PS4GPU_ACTIVITY_GFX_COMPLEX | PS4GPU_ACTIVITY_SDMA0 | PS4GPU_ACTIVITY_SDMA1)

static BOOL
IsPs4ActivityValid(const PS4GPU_ESCAPE_QUERY_ACTIVITY *Activity)
{
    return (Activity->ValidMask & PS4_ACTIVITY_KNOWN_MASK) != 0 &&
           (Activity->BusyMask & ~Activity->ValidMask) == 0;
}

static LONG
ReadPs4GpuData(GPU_STATS_ESCAPE Escape, D3DKMT_HANDLE Adapter,
               PS4GPU_ESCAPE_HEADER *Header, ULONG Op, ULONG Size)
{
    D3DKMT_ESCAPE Request = {0};
    LONG Status;

    Header->Magic = PS4GPU_ESCAPE_MAGIC;
    Header->Op = Op;
    Header->Size = Size;
    Header->AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Header->Status = (LONG)0xc00000bb;
    Request.hAdapter = Adapter;
    Request.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Request.pPrivateDriverData = Header;
    Request.PrivateDriverDataSize = Size;
    Status = Escape(&Request);
    return Status < 0 ? Status : Header->Status;
}

static LONG
ReadPs4Activity(GPU_STATS_ESCAPE Escape, D3DKMT_HANDLE Adapter,
                PS4GPU_ESCAPE_QUERY_ACTIVITY *Activity, ULONG Size)
{
    ZeroMemory(Activity, sizeof(*Activity));
    return ReadPs4GpuData(Escape, Adapter, &Activity->Header, PS4GPU_ESCAPE_OP_QUERY_ACTIVITY, Size);
}

static BOOL
ReportPs4Vram(GPU_STATS_ESCAPE Escape, D3DKMT_HANDLE Adapter)
{
    PS4GPU_ESCAPE_QUERY_INFO Info = {0};
    LONG Status = ReadPs4GpuData(Escape, Adapter, &Info.Header, PS4GPU_ESCAPE_OP_QUERY_INFO, sizeof(Info));

    if (Status < 0 || !Info.VramTotalBytes || Info.VramFreeBytes > Info.VramTotalBytes)
    {
        TestPrint("GPU_STATS_VRAM_ERROR status=0x%08lx total_bytes=%llu free_bytes=%llu\n",
                  Status, Info.VramTotalBytes, Info.VramFreeBytes);
        return FALSE;
    }
    TestPrint("GPU_STATS_VRAM physical_bytes=%llu miniport_free_bytes=%llu\n",
              Info.VramTotalBytes, Info.VramFreeBytes);
    return TRUE;
}

static BOOL
SamplePs4Activity(GPU_STATS_ESCAPE Escape, D3DKMT_HANDLE Adapter, ULONG Sample, ULONG *Seed)
{
    static const char *const Engines[] = {"gfx_complex", "sdma0", "sdma1"};
    ULONG Valid[ARRAYSIZE(Engines)] = {0};
    ULONG Busy[ARRAYSIZE(Engines)] = {0};
    ULONG Failed = 0, Engine, Mask;
    ULONG Invalid = 0;
    BOOL HaveValid = FALSE;
    PS4GPU_ESCAPE_QUERY_ACTIVITY Activity;
    DWORD Start = GetTickCount();

    while (GetTickCount() - Start < 1000)
    {
        if (ReadPs4Activity(Escape, Adapter, &Activity, sizeof(Activity)) >= 0)
        {
            if (!IsPs4ActivityValid(&Activity))
            {
                ++Invalid;
            }
            else
            {
                for (Engine = 0; Engine < ARRAYSIZE(Engines); ++Engine)
                {
                    Mask = PS4GPU_ACTIVITY_GFX_COMPLEX << Engine;
                    if (Activity.ValidMask & Mask)
                    {
                        ++Valid[Engine];
                        if (Activity.BusyMask & Mask)
                            ++Busy[Engine];
                    }
                }
            }
        }
        else
            ++Failed;

        *Seed = *Seed * 1664525u + 1013904223u;
        Sleep(3 + (*Seed >> 16) % 23);
    }

    for (Engine = 0; Engine < ARRAYSIZE(Engines); ++Engine)
    {
        if (Valid[Engine] != 0)
        {
            HaveValid = TRUE;
            TestPrint("GPU_STATS_HW sample=%lu engine=%s valid=%lu busy=%lu estimated_milli_pct=%lu failed=%lu\n",
                      Sample, Engines[Engine], Valid[Engine], Busy[Engine],
                      Busy[Engine] * 100000UL / Valid[Engine], Failed);
        }
        else
            TestPrint("GPU_STATS_HW sample=%lu engine=%s unavailable failed=%lu\n",
                      Sample, Engines[Engine], Failed);
    }
    if (Invalid != 0)
        TestPrint("GPU_STATS_HW_ERROR sample=%lu invalid=%lu\n", Sample, Invalid);
    return HaveValid && Invalid == 0;
}

static INT
RunGpuStatsProbe(BOOL RequestHardware)
{
    typedef LONG (APIENTRY *OPEN)(D3DKMT_OPENADAPTERFROMHDC *);
    typedef LONG (APIENTRY *CLOSE)(const D3DKMT_CLOSEADAPTER *);
    typedef LONG (APIENTRY *QUERY)(D3DKMT_QUERYSTATISTICS *);
    typedef LONG (APIENTRY *INFO)(const D3DKMT_QUERYADAPTERINFO *);
    HMODULE Gdi = GetModuleHandleW(L"gdi32.dll");
    OPEN Open = (OPEN)GetProcAddress(Gdi, "D3DKMTOpenAdapterFromHdc");
    CLOSE Close = (CLOSE)GetProcAddress(Gdi, "D3DKMTCloseAdapter");
    QUERY Query = (QUERY)GetProcAddress(Gdi, "D3DKMTQueryStatistics");
    INFO Info = (INFO)GetProcAddress(Gdi, "D3DKMTQueryAdapterInfo");
    GPU_STATS_ESCAPE Escape = (GPU_STATS_ESCAPE)GetProcAddress(Gdi, "D3DKMTEscape");
    D3DKMT_OPENADAPTERFROMHDC Adapter = {0};
    D3DKMT_CLOSEADAPTER Closing = {0};
    D3DKMT_QUERYSTATISTICS Stats = {0};
    D3DKMT_QUERYADAPTERINFO Information = {0};
    D3DKMT_SEGMENTSIZEINFO Memory = {0};
    D3DKMT_DRIVERVERSION Version = 0;
    ULONGLONG Previous[32] = {0};
    LARGE_INTEGER SampleTime[32] = {0};
    ULONG Nodes = 0, Segments = 0, Node, Segment, Sample, Failures = 0;
    ULONG Seed = GetTickCount();
    BOOL SampleHardware = FALSE;
    PS4GPU_ESCAPE_QUERY_ACTIVITY Activity;
    LONG Status;

    if (!Open || !Close || !Query || !Info)
        return 1;
    Adapter.hDc = GetDC(NULL);
    if (!Adapter.hDc)
        return 1;
    Status = Open(&Adapter);
    if (Status < 0 || !Adapter.hAdapter)
    {
        TestPrint("GPU_STATS_ERROR open=0x%08lx\n", Status);
        ReleaseDC(NULL, Adapter.hDc);
        return 1;
    }

    if (RequestHardware && Escape != NULL)
    {
        if (!ReportPs4Vram(Escape, Adapter.hAdapter))
            ++Failures;
        Status = ReadPs4Activity(Escape, Adapter.hAdapter, &Activity, sizeof(Activity));
        SampleHardware = (Status >= 0 && IsPs4ActivityValid(&Activity));
        TestPrint("GPU_STATS_HW_BEGIN status=0x%08lx valid_mask=0x%lx\n", Status, Activity.ValidMask);
        if (SampleHardware)
        {
            Status = ReadPs4Activity(Escape, Adapter.hAdapter, &Activity, sizeof(Activity) - sizeof(ULONG));
            TestPrint("GPU_STATS_HW_SHORT_BUFFER status=0x%08lx\n", Status);
            if (Status != (LONG)0xc0000023) ++Failures;
        }
        else
            ++Failures;
    }
    else if (RequestHardware)
    {
        TestPrint("GPU_STATS_HW_ERROR missing D3DKMTEscape\n");
        ++Failures;
    }

    Information.hAdapter = Adapter.hAdapter;
    Information.Type = KMTQAITYPE_DRIVERVERSION;
    Information.pPrivateDriverData = &Version;
    Information.PrivateDriverDataSize = sizeof(Version);
    Status = Info(&Information);
    TestPrint("GPU_STATS_VERSION status=0x%08lx version=%u\n", Status, Version);
    if (Status < 0) ++Failures;

    Information.Type = KMTQAITYPE_GETSEGMENTSIZE;
    Information.pPrivateDriverData = &Memory;
    Information.PrivateDriverDataSize = sizeof(Memory);
    Status = Info(&Information);
    if (Status < 0)
        TestPrint("GPU_STATS_WDDM_MEMORY_UNAVAILABLE status=0x%08lx\n", Status);
    else
        TestPrint("GPU_STATS_WDDM_MEMORY dedicated_video_bytes=%llu dedicated_system_bytes=%llu shared_system_bytes=%llu\n",
                  Memory.DedicatedVideoMemorySize, Memory.DedicatedSystemMemorySize,
                  Memory.SharedSystemMemorySize);

    Stats.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
    Stats.AdapterLuid = Adapter.AdapterLuid;
    Status = Query(&Stats);
    if (Status >= 0)
    {
        Nodes = Stats.QueryResult.AdapterInformation.NodeCount;
        Segments = Stats.QueryResult.AdapterInformation.NbSegments;
    }
    TestPrint("GPU_STATS_BEGIN status=0x%08lx nodes=%lu\n", Status, Nodes);
    if (Status < 0 || Nodes == 0 || Nodes > ARRAYSIZE(Previous))
    {
        ++Failures;
        goto Cleanup;
    }

    for (Node = 0; Node < Nodes; ++Node)
    {
        D3DKMT_NODEMETADATA Metadata = {0};
        Metadata.NodeOrdinalAndAdapterIndex = Node;
        Information.Type = KMTQAITYPE_NODEMETADATA;
        Information.pPrivateDriverData = &Metadata;
        Information.PrivateDriverDataSize = sizeof(Metadata);
        Status = Info(&Information);
        TestPrint("GPU_STATS_ENGINE node=%lu status=0x%08lx type=%u\n", Node, Status, Metadata.NodeData.EngineType);
        if (Status < 0) ++Failures;
    }

    for (Sample = 0; Sample <= 10; ++Sample)
    {
        if (Sample && SampleHardware)
        {
            if (!SamplePs4Activity(Escape, Adapter.hAdapter, Sample, &Seed))
                ++Failures;
        }
        else if (Sample)
            Sleep(1000);
        for (Node = 0; Node < Nodes; ++Node)
        {
            LARGE_INTEGER Now;
            ULONGLONG Running = 0, Elapsed = 0, Busy = 0;
            ZeroMemory(&Stats, sizeof(Stats));
            Stats.Type = D3DKMT_QUERYSTATISTICS_NODE;
            Stats.AdapterLuid = Adapter.AdapterLuid;
            Stats.QueryNode.NodeId = Node;
            Status = Query(&Stats);
            QueryPerformanceCounter(&Now);
            if (Status >= 0)
            {
                Running = Stats.QueryResult.NodeInformation.GlobalInformation.RunningTime.QuadPart;
                if (SampleTime[Node].QuadPart)
                {
                    Elapsed = ElapsedMicroseconds(SampleTime[Node], Now);
                    if (Running >= Previous[Node])
                        Busy = (Running - Previous[Node]) / 10;
                    else
                        ++Failures;
                }
                Previous[Node] = Running;
                SampleTime[Node] = Now;
            }
            else
            {
                SampleTime[Node].QuadPart = 0;
                ++Failures;
            }
            TestPrint("GPU_STATS_SAMPLE sample=%lu node=%lu status=0x%08lx running_100ns=%llu elapsed_us=%llu busy_us=%llu usage_milli_pct=%llu\n", Sample, Node, Status, Running, Elapsed, Busy, Elapsed ? Busy * 100000 / Elapsed : 0);
        }
        if (Sample == 0 || Sample == 10)
        {
            for (Segment = 0; Segment < Segments; ++Segment)
            {
                ZeroMemory(&Stats, sizeof(Stats));
                Stats.Type = D3DKMT_QUERYSTATISTICS_SEGMENT;
                Stats.AdapterLuid = Adapter.AdapterLuid;
                Stats.QuerySegment.SegmentId = Segment;
                Status = Query(&Stats);
                if (Status < 0) ++Failures;
                TestPrint("GPU_STATS_MEMORY sample=%lu segment=%lu status=0x%08lx limit=%llu committed=%llu resident=%llu allocations=%lu\n", Sample, Segment, Status, Stats.QueryResult.SegmentInformation.CommitLimit, Stats.QueryResult.SegmentInformation.BytesCommitted, Stats.QueryResult.SegmentInformation.BytesResident, Stats.QueryResult.SegmentInformation.Memory.AllocsResident);
            }
        }
    }

    ZeroMemory(&Stats, sizeof(Stats));
    Stats.Type = D3DKMT_QUERYSTATISTICS_NODE;
    Stats.AdapterLuid = Adapter.AdapterLuid;
    Stats.QueryNode.NodeId = Nodes;
    Status = Query(&Stats);
    TestPrint("GPU_STATS_INVALID_NODE status=0x%08lx\n", Status);
    if (Status != (LONG)0xc000000d) ++Failures;

Cleanup:
    Closing.hAdapter = Adapter.hAdapter;
    Close(&Closing);
    ReleaseDC(NULL, Adapter.hDc);
    TestPrint("GPU_STATS_RESULT failures=%lu\n", Failures);
    return Failures ? 1 : 0;
}
