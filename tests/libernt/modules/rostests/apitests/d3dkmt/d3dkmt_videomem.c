/*
 * PROJECT:     LiberNT D3DKMT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     WDDM 2.0 video memory budgeting test (QueryVideoMemoryInfo)
 * COPYRIGHT:   Copyright 2026 LiberNT WDDM Team
 *
 * D3DKMTQueryVideoMemoryInfo reports the per-process memory budget and current
 * usage for a memory segment group (local = dedicated VRAM, non-local = shared
 * system memory). It underpins the DXGI video-memory budgeting introduced with
 * WDDM 2.0. A backend with no segment in one group still reports that group
 * truthfully with a zero budget rather than inventing capacity.
 *
 * Reference: Microsoft "D3DKMTQueryVideoMemoryInfo",
 *            "D3DKMT_QUERYVIDEOMEMORYINFO structure".
 */

#include "precomp.h"

/* ---- NULL-argument contract ---- */
static void Test_QueryVideoMemoryInfo_NullArg(void)
{
    LOADFN(PFND3DKMT_QUERYVIDEOMEMORYINFO, p, "D3DKMTQueryVideoMemoryInfo");
    EXPECT_NULL_REJECTED(p, "D3DKMTQueryVideoMemoryInfo");
}

/* ---- Bogus adapter handle must fail ---- */
static void Test_QueryVideoMemoryInfo_BadHandle(void)
{
    D3DKMT_QUERYVIDEOMEMORYINFO qvm;
    NTSTATUS Status;

    LOADFN(PFND3DKMT_QUERYVIDEOMEMORYINFO, p, "D3DKMTQueryVideoMemoryInfo");

    memset(&qvm, 0, sizeof(qvm));
    qvm.hProcess = NULL;                                  /* current process */
    qvm.hAdapter = (D3DKMT_HANDLE)0xDEAD5001;
    qvm.MemorySegmentGroup = D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL;

    Status = p(&qvm);
    ok_failed(Status, "QueryVideoMemoryInfo with a bogus adapter should fail, got 0x%08lX\n", (long)Status);
}

static NTSTATUS QueryVideoMemoryInfo(PFND3DKMT_QUERYVIDEOMEMORYINFO pfn, HANDLE hProcess, D3DKMT_HANDLE hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP Group, UINT PhysicalAdapterIndex, D3DKMT_QUERYVIDEOMEMORYINFO *Info)
{
    memset(Info, 0, sizeof(*Info));
    Info->hProcess = hProcess;
    Info->hAdapter = hAdapter;
    Info->MemorySegmentGroup = Group;
    Info->PhysicalAdapterIndex = PhysicalAdapterIndex;
    return pfn(Info);
}

static void CheckVideoMemoryInfo(const char *Name, const D3DKMT_QUERYVIDEOMEMORYINFO *Info)
{
    ok(Info->CurrentReservation <= Info->AvailableForReservation, "%s reservation %llu exceeds available-for-reservation %llu\n", Name, (unsigned long long)Info->CurrentReservation, (unsigned long long)Info->AvailableForReservation);
    trace("VideoMemory %s: Budget=%llu CurrentUsage=%llu Reservation=%llu AvailForRsv=%llu\n", Name, (unsigned long long)Info->Budget, (unsigned long long)Info->CurrentUsage, (unsigned long long)Info->CurrentReservation, (unsigned long long)Info->AvailableForReservation);
}

/* ---- Real queries, validation, and explicit-process equivalence ---- */
static void Test_QueryVideoMemoryInfo_RealAdapter(void)
{
    D3DKMT_QUERYVIDEOMEMORYINFO LocalInfo;
    D3DKMT_QUERYVIDEOMEMORYINFO NonLocalInfo;
    D3DKMT_QUERYVIDEOMEMORYINFO ExplicitInfo;
    D3DKMT_HANDLE hAdapter;
    HANDLE hProcess;
    NTSTATUS Status;

    LOADFN(PFND3DKMT_QUERYVIDEOMEMORYINFO, p, "D3DKMTQueryVideoMemoryInfo");

    hAdapter = OpenAdapterFromDisplay1();
    if (!hAdapter) { skip("No adapter on \\\\.\\DISPLAY1\n"); return; }

    Status = QueryVideoMemoryInfo(p, NULL, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, 0, &LocalInfo);
    ok_succeeded(Status, "QueryVideoMemoryInfo(LOCAL) failed 0x%08lX\n", (long)Status);
    if (NT_SUCCESS(Status)) CheckVideoMemoryInfo("LOCAL", &LocalInfo);

    Status = QueryVideoMemoryInfo(p, NULL, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_NON_LOCAL, 0, &NonLocalInfo);
    ok_succeeded(Status, "QueryVideoMemoryInfo(NON_LOCAL) failed 0x%08lX\n", (long)Status);
    if (NT_SUCCESS(Status)) CheckVideoMemoryInfo("NON_LOCAL", &NonLocalInfo);

    Status = QueryVideoMemoryInfo(p, NULL, hAdapter, (D3DKMT_MEMORY_SEGMENT_GROUP)2, 0, &ExplicitInfo);
    ok_failed(Status, "QueryVideoMemoryInfo accepted invalid segment group 2\n");

    Status = QueryVideoMemoryInfo(p, NULL, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, 1, &ExplicitInfo);
    ok_failed(Status, "QueryVideoMemoryInfo accepted unsupported physical adapter index 1\n");

    Status = QueryVideoMemoryInfo(p, (HANDLE)(ULONG_PTR)0xDEAD5002, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, 0, &ExplicitInfo);
    ok_failed(Status, "QueryVideoMemoryInfo accepted a bogus process handle\n");

    hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetCurrentProcessId());
    ok(hProcess != NULL, "OpenProcess(PROCESS_QUERY_INFORMATION) failed, error %lu\n", GetLastError());
    if (hProcess != NULL)
    {
        Status = QueryVideoMemoryInfo(p, hProcess, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, 0, &ExplicitInfo);
        ok_succeeded(Status, "QueryVideoMemoryInfo with an explicit current-process handle failed 0x%08lX\n", (long)Status);
        if (NT_SUCCESS(Status) && NT_SUCCESS(QueryVideoMemoryInfo(p, NULL, hAdapter, D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL, 0, &LocalInfo)))
        {
            ok(ExplicitInfo.Budget == LocalInfo.Budget, "Explicit-process budget %llu differs from implicit-process budget %llu\n", (unsigned long long)ExplicitInfo.Budget, (unsigned long long)LocalInfo.Budget);
            ok(ExplicitInfo.CurrentReservation == LocalInfo.CurrentReservation, "Explicit-process reservation %llu differs from implicit-process reservation %llu\n", (unsigned long long)ExplicitInfo.CurrentReservation, (unsigned long long)LocalInfo.CurrentReservation);
            ok(ExplicitInfo.AvailableForReservation == LocalInfo.AvailableForReservation, "Explicit-process available reservation %llu differs from implicit-process value %llu\n", (unsigned long long)ExplicitInfo.AvailableForReservation, (unsigned long long)LocalInfo.AvailableForReservation);
        }
        CloseHandle(hProcess);
    }

    CloseAdapter(hAdapter);
}

START_TEST(videomem)
{
    Test_QueryVideoMemoryInfo_NullArg();
    Test_QueryVideoMemoryInfo_BadHandle();
    Test_QueryVideoMemoryInfo_RealAdapter();
}

static NTSTATUS QueryReservation(PFND3DKMT_QUERYVIDEOMEMORYINFO Query,
                                 HANDLE Process, D3DKMT_HANDLE Adapter,
                                 D3DKMT_MEMORY_SEGMENT_GROUP Group,
                                 D3DKMT_QUERYVIDEOMEMORYINFO *Info)
{
    NTSTATUS Status;

    memset(Info, 0, sizeof(*Info));
    Info->hProcess = Process;
    Info->hAdapter = Adapter;
    Info->MemorySegmentGroup = Group;
    Info->CurrentReservation = ~(UINT64)0;
    Info->AvailableForReservation = ~(UINT64)0;
    Status = Query(Info);
    if (Status == STATUS_SUCCESS &&
        (Info->CurrentReservation == ~(UINT64)0 ||
         Info->AvailableForReservation == ~(UINT64)0))
        return STATUS_DATA_ERROR;
    return Status;
}

START_TEST(vidmmbudget)
{
    const UINT64 Step = 64 * 1024;
    const D3DKMT_MEMORY_SEGMENT_GROUP Groups[2] =
    {
        D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL,
        D3DKMT_MEMORY_SEGMENT_GROUP_NON_LOCAL
    };
    D3DKMT_QUERYVIDEOMEMORYINFO Before[2], After;
    D3DKMT_CHANGEVIDEOMEMORYRESERVATION Request = {0};
    D3DKMT_HANDLE Adapter;
    UINT64 Desired[2];
    UINT Index, Selected;
    NTSTATUS Status;

    LOADFN(PFND3DKMT_QUERYVIDEOMEMORYINFO, Query, "D3DKMTQueryVideoMemoryInfo");
    LOADFN(PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION, Set, "D3DKMTChangeVideoMemoryReservation");

    Adapter = OpenRenderAdapter();
    if (!Adapter)
    {
        skip("No render-capable adapter for the video-memory reservation test\n");
        return;
    }

    for (Index = 0; Index < ARRAYSIZE(Groups); ++Index)
    {
        Status = QueryReservation(Query, NULL, Adapter, Groups[Index], &Before[Index]);
        if (Status == STATUS_NOT_SUPPORTED || Status == STATUS_NOT_IMPLEMENTED)
        {
            skip("QueryVideoMemoryInfo does not report segment group %u (0x%08lX)\n",
                 (unsigned)Groups[Index], (long)Status);
            goto Cleanup;
        }
        if (Status != STATUS_SUCCESS)
        {
            ok(0, "Initial reservation query for group %u failed or left outputs untouched: 0x%08lX\n",
               (unsigned)Groups[Index], (long)Status);
            goto Cleanup;
        }
        Desired[Index] = Before[Index].CurrentReservation == Step ? 2 * Step : Step;
    }

    for (Selected = 0; Selected < ARRAYSIZE(Groups); ++Selected)
    {
        if (Before[Selected].AvailableForReservation >= Desired[Selected])
            break;
    }
    if (Selected == ARRAYSIZE(Groups))
    {
        skip("Neither video-memory segment group can grant the test reservation\n");
        goto Cleanup;
    }
    Request.hAdapter = Adapter;
    Request.MemorySegmentGroup = Groups[Selected];
    Request.Reservation = Desired[Selected];
    Status = Set(&Request);
    if (Status == STATUS_NOT_SUPPORTED || Status == STATUS_NOT_IMPLEMENTED)
    {
        skip("ChangeVideoMemoryReservation is unavailable (0x%08lX)\n", (long)Status);
        goto Cleanup;
    }
    ok(Status == STATUS_SUCCESS, "Changing group %u reservation failed: 0x%08lX\n",
       (unsigned)Groups[Selected], (long)Status);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    for (Index = 0; Index < ARRAYSIZE(Groups); ++Index)
    {
        UINT64 Expected = Index == Selected ? Desired[Selected] : Before[Index].CurrentReservation;

        Status = QueryReservation(Query, NULL, Adapter, Groups[Index], &After);
        ok(Status == STATUS_SUCCESS && After.CurrentReservation == Expected,
           "Reservation readback for group %u: status 0x%08lX, observed %llu, expected %llu\n",
           (unsigned)Groups[Index], (long)Status,
           (unsigned long long)After.CurrentReservation, (unsigned long long)Expected);
        if (Status == STATUS_SUCCESS)
            trace("Group %u reservation: before %llu, after %llu\n", (unsigned)Groups[Index],
                  (unsigned long long)Before[Index].CurrentReservation,
                  (unsigned long long)After.CurrentReservation);
    }

    Request.Reservation = Before[Selected].CurrentReservation;
    Status = Set(&Request);
    ok(Status == STATUS_SUCCESS, "Restoring group %u reservation failed: 0x%08lX\n",
       (unsigned)Groups[Selected], (long)Status);
    Status = QueryReservation(Query, NULL, Adapter, Groups[Selected], &After);
    ok(Status == STATUS_SUCCESS && After.CurrentReservation == Request.Reservation,
       "Restored group %u: status 0x%08lX, observed %llu, expected %llu\n",
       (unsigned)Groups[Selected], (long)Status,
       (unsigned long long)After.CurrentReservation, (unsigned long long)Request.Reservation);

Cleanup:
    CloseAdapter(Adapter);
}

#define VIDMM_EXIT_TIMEOUT 10000
#define VIDMM_EXIT_RETIRE_TIMEOUT 2000

typedef struct
{
    LUID Luid;
    D3DKMT_MEMORY_SEGMENT_GROUP Group;
    UINT64 Reservation;
    NTSTATUS OpenStatus;
    BOOL Opened;
    NTSTATUS QueryStatus;
    BOOL SetAttempted;
    NTSTATUS SetStatus;
    UINT64 Before;
    UINT64 Available;
} VIDMM_EXIT_STATE;

static BOOL ReservationUnsupported(NTSTATUS Status)
{
    return Status == STATUS_NOT_SUPPORTED || Status == STATUS_NOT_IMPLEMENTED;
}

static void VidMmExitChild(HANDLE Mapping, HANDLE Ready, HANDLE Release)
{
    PFN_D3DKMTOpenAdapterFromLuid Open =
        (PFN_D3DKMTOpenAdapterFromLuid)LoadD3DKMTProc("D3DKMTOpenAdapterFromLuid");
    PFND3DKMT_QUERYVIDEOMEMORYINFO Query =
        (PFND3DKMT_QUERYVIDEOMEMORYINFO)LoadD3DKMTProc("D3DKMTQueryVideoMemoryInfo");
    PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION Set =
        (PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION)LoadD3DKMTProc("D3DKMTChangeVideoMemoryReservation");
    VIDMM_EXIT_STATE *State;
    D3DKMT_OPENADAPTERFROMLUID Adapter = {0};
    D3DKMT_QUERYVIDEOMEMORYINFO Info;
    D3DKMT_CHANGEVIDEOMEMORYRESERVATION Request = {0};

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    State = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, sizeof(*State));
    if (!State || !Open || !Query || !Set)
        ExitProcess(1);

    Adapter.AdapterLuid = State->Luid;
    State->OpenStatus = Open(&Adapter);
    State->Opened = State->OpenStatus == STATUS_SUCCESS && Adapter.hAdapter != 0;
    if (State->Opened)
    {
        State->QueryStatus = QueryReservation(Query, NULL, Adapter.hAdapter, State->Group, &Info);
        if (State->QueryStatus == STATUS_SUCCESS)
        {
            State->Before = Info.CurrentReservation;
            State->Available = Info.AvailableForReservation;
            if (State->Available >= State->Reservation && State->Before != State->Reservation)
            {
                Request.hAdapter = Adapter.hAdapter;
                Request.MemorySegmentGroup = State->Group;
                Request.Reservation = State->Reservation;
                State->SetAttempted = TRUE;
                State->SetStatus = Set(&Request);
            }
        }
    }
    if (!SetEvent(Ready))
        ExitProcess(2);
    ExitProcess(WaitForSingleObject(Release, 3 * VIDMM_EXIT_TIMEOUT));
}

static void TestReservationExit(PFND3DKMT_QUERYVIDEOMEMORYINFO Query,
                                D3DKMT_HANDLE Adapter, LUID Luid,
                                D3DKMT_MEMORY_SEGMENT_GROUP Group,
                                UINT64 Before, UINT64 Reservation)
{
    SECURITY_ATTRIBUTES Security = {sizeof(Security), NULL, TRUE};
    STARTUPINFOW Startup = {0};
    PROCESS_INFORMATION Child = {0};
    HANDLE Mapping = NULL, Ready = NULL, Release = NULL, WaitHandles[2];
    VIDMM_EXIT_STATE *State = NULL;
    D3DKMT_QUERYVIDEOMEMORYINFO Info;
    WCHAR Path[MAX_PATH], Command[MAX_PATH + 128];
    DWORD Length, Wait, Start, Code = STILL_ACTIVE;
    NTSTATUS Status;
    BOOL Ret, Observed = FALSE;

    Mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &Security, PAGE_READWRITE,
                                 0, sizeof(*State), NULL);
    Ready = CreateEventW(&Security, TRUE, FALSE, NULL);
    Release = CreateEventW(&Security, TRUE, FALSE, NULL);
    if (!Mapping || !Ready || !Release)
    {
        ok(0, "Creating child protocol objects failed, mapping=%p ready=%p release=%p\n",
           Mapping, Ready, Release);
        goto Cleanup;
    }
    State = MapViewOfFile(Mapping, FILE_MAP_WRITE, 0, 0, sizeof(*State));
    ok(State != NULL, "Mapping child protocol state failed: %lu\n", GetLastError());
    if (!State)
        goto Cleanup;
    State->Luid = Luid;
    State->Group = Group;
    State->Reservation = Reservation;

    Length = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    ok(Length && Length < ARRAYSIZE(Path), "Getting the test executable path failed: %lu\n", GetLastError());
    if (!Length || Length >= ARRAYSIZE(Path))
        goto Cleanup;
    if (_snwprintf(Command, ARRAYSIZE(Command), L"\"%ls\" vidmmexit child %p %p %p",
                   Path, Mapping, Ready, Release) < 0)
    {
        ok(0, "Reservation child command line was truncated\n");
        goto Cleanup;
    }
    Startup.cb = sizeof(Startup);
    Ret = CreateProcessW(Path, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Child);
    ok(Ret, "Creating reservation child failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;
    CloseHandle(Child.hThread);

    WaitHandles[0] = Child.hProcess;
    WaitHandles[1] = Ready;
    Wait = WaitForMultipleObjects(ARRAYSIZE(WaitHandles), WaitHandles, FALSE, VIDMM_EXIT_TIMEOUT);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(Child.hProcess, &Code);
    ok(Wait == WAIT_OBJECT_0 + 1, "Child did not report readiness: wait %#lx, exit %#lx\n", Wait, Code);
    if (Wait != WAIT_OBJECT_0 + 1)
        goto Cleanup;

    trace("Child open on group %u: status %#lx\n", (unsigned)Group, (long)State->OpenStatus);
    ok(State->Opened, "Child did not reopen the same adapter: status %#lx\n", (long)State->OpenStatus);
    if (!State->Opened)
        goto ReleaseChild;
    trace("Child reservation query: status %#lx, initial %llu, available %llu\n",
          (long)State->QueryStatus, (unsigned long long)State->Before,
          (unsigned long long)State->Available);
    if (ReservationUnsupported(State->QueryStatus))
    {
        skip("Reservation query unavailable in the child process: %#lx\n", (long)State->QueryStatus);
        goto ReleaseChild;
    }
    ok(State->QueryStatus == STATUS_SUCCESS, "Child reservation query failed: %#lx\n", (long)State->QueryStatus);
    if (State->QueryStatus != STATUS_SUCCESS)
        goto ReleaseChild;
    if (State->Available < Reservation)
    {
        skip("Child cannot reserve %llu bytes in group %u (available %llu)\n",
             (unsigned long long)Reservation, (unsigned)Group, (unsigned long long)State->Available);
        goto ReleaseChild;
    }
    if (State->SetAttempted)
        trace("Child reservation change to %llu: status %#lx\n",
              (unsigned long long)Reservation, (long)State->SetStatus);
    if (State->SetAttempted && ReservationUnsupported(State->SetStatus))
    {
        skip("Reservation change unavailable in the child process: %#lx\n", (long)State->SetStatus);
        goto ReleaseChild;
    }
    ok(State->Before != Reservation && State->SetAttempted && State->SetStatus == STATUS_SUCCESS,
       "Child did not set a distinct reservation: initial %llu, request %llu, status %#lx\n",
       (unsigned long long)State->Before, (unsigned long long)Reservation, (long)State->SetStatus);
    if (State->Before == Reservation || !State->SetAttempted || State->SetStatus != STATUS_SUCCESS)
        goto ReleaseChild;

    Status = QueryReservation(Query, Child.hProcess, Adapter, Group, &Info);
    trace("Live child reservation: status %#lx, value %llu\n",
          (long)Status, (unsigned long long)Info.CurrentReservation);
    if (ReservationUnsupported(Status) || Status == STATUS_ACCESS_DENIED || Status == STATUS_PRIVILEGE_NOT_HELD)
    {
        skip("Live cross-process reservation query unavailable: %#lx\n", (long)Status);
        goto ReleaseChild;
    }
    Observed = Status == STATUS_SUCCESS && Info.CurrentReservation == Reservation;
    ok(Observed, "Alive child should own %llu bytes: status %#lx, read %llu\n",
       (unsigned long long)Reservation, (long)Status, (unsigned long long)Info.CurrentReservation);
    Status = QueryReservation(Query, NULL, Adapter, Group, &Info);
    trace("Parent reservation while child is alive: status %#lx, value %llu, available %llu\n",
          (long)Status, (unsigned long long)Info.CurrentReservation,
          (unsigned long long)Info.AvailableForReservation);
    ok(Status == STATUS_SUCCESS && Info.CurrentReservation == Before,
       "Child changed parent's reservation while alive: status %#lx, read %llu, expected %llu\n",
       (long)Status, (unsigned long long)Info.CurrentReservation, (unsigned long long)Before);

ReleaseChild:
    Ret = SetEvent(Release);
    ok(Ret, "Releasing child to exit failed: %lu\n", GetLastError());
    if (!Ret)
        goto Cleanup;
    Wait = WaitForSingleObject(Child.hProcess, VIDMM_EXIT_TIMEOUT);
    ok(Wait == WAIT_OBJECT_0, "Child did not exit without explicit KMT teardown: wait %#lx\n", Wait);
    if (Wait != WAIT_OBJECT_0)
        goto Cleanup;
    Ret = GetExitCodeProcess(Child.hProcess, &Code);
    trace("Child wait %#lx, exit code %#lx\n", Wait, Code);
    ok(Ret && Code == 0, "Unexpected child exit code %#lx (query %d)\n", Code, Ret);
    if (!Ret || Code != 0 || !Observed)
        goto Cleanup;

    Start = GetTickCount();
    for (;;)
    {
        memset(&Info, 0, sizeof(Info));
        Info.hProcess = Child.hProcess;
        Info.hAdapter = Adapter;
        Info.MemorySegmentGroup = Group;
        Info.CurrentReservation = ~(UINT64)0;
        Status = Query(&Info);
        if (Status != STATUS_SUCCESS || Info.CurrentReservation == 0 ||
            Info.CurrentReservation == ~(UINT64)0 ||
            GetTickCount() - Start >= VIDMM_EXIT_RETIRE_TIMEOUT)
        {
            break;
        }
        Sleep(20);
    }
    trace("Exited child reservation after %lu ms: status %#lx, value %llu\n",
          GetTickCount() - Start, (long)Status, (unsigned long long)Info.CurrentReservation);
    /* The API does not specify an exact status for a terminated process. */
    ok(!NT_SUCCESS(Status) || (Status == STATUS_SUCCESS && Info.CurrentReservation == 0),
       "Exited child still has an observable reservation: status %#lx, read %llu\n",
       (long)Status, (unsigned long long)Info.CurrentReservation);
    Status = QueryReservation(Query, NULL, Adapter, Group, &Info);
    trace("Parent reservation after exit: status %#lx, value %llu, available %llu\n",
          (long)Status, (unsigned long long)Info.CurrentReservation,
          (unsigned long long)Info.AvailableForReservation);
    ok(Status == STATUS_SUCCESS && Info.CurrentReservation == Before,
       "Child exit changed parent's reservation: status %#lx, read %llu, expected %llu\n",
       (long)Status, (unsigned long long)Info.CurrentReservation, (unsigned long long)Before);

Cleanup:
    if (Child.hProcess)
    {
        if (WaitForSingleObject(Child.hProcess, 0) == WAIT_TIMEOUT)
        {
            Ret = TerminateProcess(Child.hProcess, 1);
            ok(Ret || WaitForSingleObject(Child.hProcess, 0) == WAIT_OBJECT_0,
               "Terminating unfinished child failed: %lu\n", GetLastError());
            Wait = WaitForSingleObject(Child.hProcess, VIDMM_EXIT_RETIRE_TIMEOUT);
            ok(Wait == WAIT_OBJECT_0, "Child still running after timeout cleanup: %#lx\n", Wait);
        }
        CloseHandle(Child.hProcess);
    }
    if (State) UnmapViewOfFile(State);
    if (Release) CloseHandle(Release);
    if (Ready) CloseHandle(Ready);
    if (Mapping) CloseHandle(Mapping);
}

START_TEST(vidmmexit)
{
    D3DKMT_HANDLE Adapter;
    D3DKMT_QUERYVIDEOMEMORYINFO Info;
    D3DKMT_MEMORY_SEGMENT_GROUP Group;
    LUID Luid;
    UINT64 Reservation;
    NTSTATUS Status;
    BOOL Selected = FALSE;
    char **Argv;
    int Argc = winetest_get_mainargs(&Argv);

    if (Argc > 2 && !strcmp(Argv[2], "child"))
    {
        if (Argc != 6)
            ExitProcess(3);
        VidMmExitChild((HANDLE)(ULONG_PTR)_strtoui64(Argv[3], NULL, 16),
                       (HANDLE)(ULONG_PTR)_strtoui64(Argv[4], NULL, 16),
                       (HANDLE)(ULONG_PTR)_strtoui64(Argv[5], NULL, 16));
        return;
    }

    LOADFN(PFND3DKMT_QUERYVIDEOMEMORYINFO, Query, "D3DKMTQueryVideoMemoryInfo");
    if (!LoadD3DKMTProc("D3DKMTChangeVideoMemoryReservation"))
    {
        skip("D3DKMTChangeVideoMemoryReservation not exported by gdi32.dll\n");
        return;
    }
    Adapter = OpenRenderAdapterEx(&Luid, NULL);
    if (!Adapter)
    {
        skip("No render-capable adapter for the reservation exit test\n");
        return;
    }
    for (Group = D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL; Group <= D3DKMT_MEMORY_SEGMENT_GROUP_NON_LOCAL; ++Group)
    {
        Status = QueryReservation(Query, NULL, Adapter, Group, &Info);
        trace("Parent group %u baseline: status %#lx, reservation %llu, available %llu\n",
              (unsigned)Group, (long)Status, (unsigned long long)Info.CurrentReservation,
              (unsigned long long)Info.AvailableForReservation);
        if (ReservationUnsupported(Status))
            continue;
        if (Status != STATUS_SUCCESS)
        {
            ok(0, "Parent reservation query failed: %#lx\n", (long)Status);
            goto Cleanup;
        }
        Reservation = Info.CurrentReservation == 64 * 1024 ? 128 * 1024 : 64 * 1024;
        if (Info.AvailableForReservation >= Reservation)
        {
            Selected = TRUE;
            break;
        }
    }
    if (Selected)
        TestReservationExit(Query, Adapter, Luid, Group, Info.CurrentReservation, Reservation);
    else
        skip("No video-memory segment group can grant the test reservation\n");

Cleanup:
    CloseAdapter(Adapter);
}
