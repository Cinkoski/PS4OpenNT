/*
 * PROJECT:     PS4OpenNT video memory hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Check eviction under memory pressure and the reported video memory budget
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3dkmthk.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ARRAYSIZE
#define ARRAYSIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define MIB (1024U * 1024U)
#define NOT_SUPPORTED ((NTSTATUS)0xC00000BBL)
#define NOT_IMPLEMENTED ((NTSTATUS)0xC0000002L)

#define GPU_TIMEOUT 15000       /* ms for one submission */
#define STEP_TIMEOUT 60000      /* ms without progress */
#define CASE_TIMEOUT 600000     /* ms for all steps of a case */
#define CHILD_TIMEOUT 60000     /* ms that the other process waits before it gives up */

enum { PASSED, FAILED, SKIPPED, HUNG };

typedef HRESULT (WINAPI *CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
        const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

static HANDLE Log = INVALID_HANDLE_VALUE;
static CREATE_DEVICE CreateDevice;
static ID3D11Device *Dev;
static ID3D11DeviceContext *Ctx;
static ID3D11Query *Event;
static DXGI_ADAPTER_DESC Desc;
static const char *volatile CaseName;
static volatile LONG StepStart;
static DWORD CaseStart, LastPrint;
static UINT Result;
static char Message[512];

/* A crash or a hang must not lose a line, so each one goes to the disk. */
static void Print(const char *Format, ...)
{
    char Line[800];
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
        if (Name != NULL && (LONG)GetTickCount() - StepStart > STEP_TIMEOUT)
        {
            Print("FAIL %s: hang, no progress for %d s; stopping here", Name, STEP_TIMEOUT / 1000);
            TerminateProcess(GetCurrentProcess(), 3);
        }
    }
}

/* The first outcome of a case counts. Always returns false. */
static bool Finish(UINT Outcome, const char *Format, ...)
{
    va_list Args;

    if (Result == PASSED)
    {
        Result = Outcome;
        va_start(Args, Format);
        _vsnprintf(Message, sizeof(Message) - 1, Format, Args);
        va_end(Args);
    }
    return false;
}

static bool Check(HRESULT Hr, const char *What)
{
    return SUCCEEDED(Hr) || Finish(FAILED, "%s returned 0x%08lx", What, (ULONG)Hr);
}

/* A step ended. The LAN tools take a program that prints nothing for 3 minutes for hung. */
static bool Progress(const char *What, UINT Done, UINT Count)
{
    DWORD Now = GetTickCount();

    StepStart = (LONG)Now;
    if (Now - LastPrint > 10000)
    {
        LastPrint = Now;
        Print("  %s %u of %u", What, Done, Count);
    }
    return Now - CaseStart < CASE_TIMEOUT ||
           Finish(FAILED, "too slow: %s %u of %u after %u s", What, Done, Count, CASE_TIMEOUT / 1000);
}

static bool WaitIdle(void)
{
    DWORD Start = GetTickCount();
    BOOL Done = FALSE;
    HRESULT Hr;

    Ctx->End(Event);
    while ((Hr = Ctx->GetData(Event, &Done, sizeof(Done), 0)) == S_FALSE)
    {
        if (GetTickCount() - Start > GPU_TIMEOUT)
            return Finish(HUNG, "GPU timeout: no query result after %d s (device state 0x%08lx)",
                          GPU_TIMEOUT / 1000, (ULONG)Dev->GetDeviceRemovedReason());
        Sleep(1);
    }
    return Check(Hr, "GetData") && Check(Dev->GetDeviceRemovedReason(), "GetDeviceRemovedReason");
}

static bool OpenDevice(void)
{
    static const D3D_FEATURE_LEVEL Levels[] = {D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    const D3D11_QUERY_DESC Query = {D3D11_QUERY_EVENT, 0};
    HMODULE D3d11 = LoadLibraryA("d3d11.dll");
    D3D_FEATURE_LEVEL Level;
    IDXGIDevice *Dxgi = NULL;
    IDXGIAdapter *Adapter = NULL;
    HRESULT Hr;

    CreateDevice = D3d11 ? (CREATE_DEVICE)(void *)GetProcAddress(D3d11, "D3D11CreateDevice") : NULL;
    if (CreateDevice == NULL)
        return Finish(FAILED, "d3d11.dll is missing");
    Hr = CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, Levels, ARRAYSIZE(Levels), D3D11_SDK_VERSION,
                      &Dev, &Level, &Ctx);
    if (!Check(Hr, "D3D11CreateDevice") || !Check(Dev->CreateQuery(&Query, &Event), "CreateQuery") ||
        !Check(Dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&Dxgi), "QueryInterface"))
        return false;
    Hr = Dxgi->GetAdapter(&Adapter);
    Dxgi->Release();
    if (!Check(Hr, "GetAdapter"))
        return false;
    Hr = Adapter->GetDesc(&Desc);
    Adapter->Release();
    return Check(Hr, "GetDesc");
}

/* ---------------------------------------------------------------- blocks -- */

/* Each block has BLOCK_BYTES, in one of three places. */
#define BLOCK_WIDTH 512U
#define BLOCK_HEIGHT 1024U
#define BLOCK_BYTES (BLOCK_WIDTH * BLOCK_HEIGHT * 4U)
#define TOUCH 64U               /* width and height, or 1/256 of the bytes, that one use copies */

enum KIND
{
    KIND_TEXTURE,               /* prefers VRAM */
    KIND_BUFFER,                /* prefers VRAM */
    KIND_POOL,                  /* dynamic: only the RAM pool */
};

struct Block
{
    ID3D11Resource *Resource;
    KIND Kind;
    UINT Seed;
};

/* The staging resources that every block goes through, one of each form. */
static ID3D11Resource *Upload[2], *Readback[2], *Scratch[2];

static UINT Word(UINT Seed, UINT Index)
{
    return Seed * 0x9E3779B1U ^ Index * 0x01000193U;
}

static ID3D11Resource *Create(bool Texture, D3D11_USAGE Usage, UINT Bind, UINT Cpu, UINT Part, const void *Bytes)
{
    const D3D11_SUBRESOURCE_DATA Initial = {Bytes, 0, 0};
    ID3D11Resource *Resource = NULL;
    HRESULT Hr;

    if (Texture)
    {
        const D3D11_TEXTURE2D_DESC What = {Part ? Part : BLOCK_WIDTH, Part ? Part : BLOCK_HEIGHT, 1, 1,
                                           DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, Usage, Bind, Cpu, 0};
        Hr = Dev->CreateTexture2D(&What, NULL, (ID3D11Texture2D **)&Resource);
    }
    else
    {
        const D3D11_BUFFER_DESC What = {Part ? Part * Part * 4 : BLOCK_BYTES, Usage, Bind, Cpu, 0, 0};
        Hr = Dev->CreateBuffer(&What, Bytes ? &Initial : NULL, (ID3D11Buffer **)&Resource);
    }
    return Check(Hr, Texture ? "CreateTexture2D" : "CreateBuffer") ? Resource : NULL;
}

static bool CreateStaging(void)
{
    for (UINT i = 0; i < 2; ++i)
    {
        Upload[i] = Create(i != 0, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, 0, NULL);
        Readback[i] = Create(i != 0, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, NULL);
        Scratch[i] = Create(i != 0, D3D11_USAGE_DEFAULT, i ? D3D11_BIND_SHADER_RESOURCE : D3D11_BIND_VERTEX_BUFFER,
                            0, TOUCH, NULL);
    }
    return Result == PASSED;
}

/* The GPU writes the block, so only the GPU copy in video memory is current. */
static bool Write(Block &B, UINT Seed)
{
    const UINT Form = B.Kind == KIND_TEXTURE;
    D3D11_MAPPED_SUBRESOURCE Mapped;

    if (!Check(Ctx->Map(Upload[Form], 0, D3D11_MAP_WRITE, 0, &Mapped), "Map (upload)"))
        return false;
    for (UINT y = 0; y < BLOCK_HEIGHT; ++y)
    {
        UINT *Row = (UINT *)((BYTE *)Mapped.pData + y * (Form ? Mapped.RowPitch : BLOCK_WIDTH * 4));
        for (UINT x = 0; x < BLOCK_WIDTH; ++x)
            Row[x] = Word(Seed, y * BLOCK_WIDTH + x);
    }
    Ctx->Unmap(Upload[Form], 0);
    Ctx->CopyResource(B.Resource, Upload[Form]);
    B.Seed = Seed;
    return WaitIdle();
}

static bool CreateBlock(Block &B, KIND Kind, UINT Seed)
{
    static UINT Words[BLOCK_BYTES / 4];

    B.Kind = Kind;
    B.Seed = Seed;
    if (Kind == KIND_POOL)
    {
        for (UINT i = 0; i < ARRAYSIZE(Words); ++i)
            Words[i] = Word(Seed, i);
        B.Resource = Create(false, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, Words);
        return B.Resource != NULL;
    }
    B.Resource = Create(Kind == KIND_TEXTURE, D3D11_USAGE_DEFAULT,
                        Kind == KIND_TEXTURE ? D3D11_BIND_SHADER_RESOURCE : D3D11_BIND_VERTEX_BUFFER, 0, 0, NULL);
    return B.Resource != NULL && Write(B, Seed);
}

/* One submission that needs the block in GPU memory. */
static void Use(const Block &B)
{
    const UINT Form = B.Kind == KIND_TEXTURE;
    const D3D11_BOX Box = {0, 0, 0, Form ? TOUCH : TOUCH * TOUCH * 4, Form ? TOUCH : 1, 1};

    Ctx->CopySubresourceRegion(Scratch[Form], 0, 0, 0, 0, B.Resource, 0, &Box);
    Ctx->Flush();
}

static bool Verify(const Block &B, UINT Index)
{
    static const char *const Kinds[] = {"texture", "buffer", "pool buffer"};
    const UINT Form = B.Kind == KIND_TEXTURE;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    UINT Wrong = 0, First = 0, Got = 0, Checked = 0;

    Ctx->CopyResource(Readback[Form], B.Resource);
    if (!WaitIdle() || !Check(Ctx->Map(Readback[Form], 0, D3D11_MAP_READ, 0, &Mapped), "Map (readback)"))
        return false;
    /* Each row is copied in one go first, because the mapping may be uncached. */
    for (UINT i = 0; i < BLOCK_BYTES / 4; ++i)
    {
        static UINT Row[BLOCK_WIDTH];
        const UINT Pitch = Form ? Mapped.RowPitch : BLOCK_WIDTH * 4;

        if (i % BLOCK_WIDTH == 0)
            memcpy(Row, (const BYTE *)Mapped.pData + i / BLOCK_WIDTH * Pitch, sizeof(Row));
        const UINT Value = Row[i % BLOCK_WIDTH];

        ++Checked;
        if (Value != Word(B.Seed, i) && Wrong++ == 0)
        {
            First = i;
            Got = Value;
        }
    }
    Ctx->Unmap(Readback[Form], 0);
    return Wrong == 0 ||
           Finish(FAILED, "block %u (%s): %u of %u DWORDs wrong, first at DWORD %u: got %08x, expected %08x",
                  Index, Kinds[B.Kind], Wrong, Checked, First, Got, Word(B.Seed, First));
}

/* Only for the log: which blocks the driver says it evicted. */
static void PrintResidency(const Block *Blocks, UINT Hot, UINT Count)
{
    UINT Evicted[2] = {}, Known = 0;
    IDXGIDevice *Dxgi = NULL;

    if (FAILED(Dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&Dxgi)))
        return;
    for (UINT i = 0; i < Count; ++i)
    {
        IUnknown *Resource = Blocks[i].Resource;
        DXGI_RESIDENCY State = DXGI_RESIDENCY_FULLY_RESIDENT;

        if (SUCCEEDED(Dxgi->QueryResourceResidency(&Resource, &State, 1)))
        {
            ++Known;
            Evicted[i >= Hot] += State == DXGI_RESIDENCY_EVICTED_TO_DISK;
        }
    }
    Dxgi->Release();
    Print("  evicted: %u of %u hot and %u of %u cold blocks (%u answers)",
          Evicted[0], Hot, Evicted[1], Count - Hot, Known);
}

/*
 * The blocks need more than the RAM pool (192 or 208 MiB) and more than the VRAM, so
 * VidMm has to evict and restore them. A block that lost its data shows a wrong pattern.
 */
static void Pressure(void)
{
    const UINT PoolBlocks = 320 * MIB / BLOCK_BYTES;
    const UINT MaxLocalBlocks = 1024 * MIB / BLOCK_BYTES;
    const UINT VramBlocks = (UINT)MIN((ULONGLONG)Desc.DedicatedVideoMemory / BLOCK_BYTES, (ULONGLONG)MaxLocalBlocks);
    const UINT LocalBlocks = MIN(MAX(VramBlocks + 64 * MIB / BLOCK_BYTES, 128 * MIB / BLOCK_BYTES), MaxLocalBlocks);
    const UINT Count = PoolBlocks + LocalBlocks;
    /* In use all the time. They must fit, next to the desktop, into a VRAM segment of 32 MiB. */
    const UINT Hot = 8;
    MEMORYSTATUSEX Memory = {sizeof(Memory)};
    DWORD Start;
    Block *Blocks;
    UINT i, j;

    GlobalMemoryStatusEx(&Memory);
    Print("  %u MiB for the RAM pool, %u MiB for %u MiB of VRAM; %u MiB of RAM free", PoolBlocks * 2, LocalBlocks * 2,
          (UINT)(Desc.DedicatedVideoMemory / MIB), (UINT)(Memory.ullAvailPhys / MIB));
    if (Memory.ullAvailPhys / MIB < Count * 2ULL + 512)
    {
        Finish(SKIPPED, "needs %u MiB of free RAM", Count * 2 + 512);
        return;
    }
    Blocks = (Block *)calloc(Count, sizeof(*Blocks));
    if (Blocks == NULL)
    {
        Finish(FAILED, "out of memory");
        return;
    }
    if (!CreateStaging())
        goto Done;

    /* The first blocks are hot: four of the pool, two textures and two buffers. */
    for (i = 0; i < Count; ++i)
    {
        const bool Pool = i < Hot ? i % 2 == 0 : i - Hot < PoolBlocks - Hot / 2;
        if (!CreateBlock(Blocks[i], Pool ? KIND_POOL : i % 4 < 2 ? KIND_TEXTURE : KIND_BUFFER, i + 1) ||
            !Progress("created", i + 1, Count))
            goto Done;
        /* Only a use needs a place in GPU memory for a pool block. */
        if (Pool)
        {
            Use(Blocks[i]);
            if (!WaitIdle())
                goto Done;
        }
    }

    /* New data for the hot blocks: their first version in system memory is stale now. */
    for (i = 0; i < Hot; ++i)
        if (Blocks[i].Kind != KIND_POOL && !Write(Blocks[i], Count + i + 1))
            goto Done;

    /* The cold blocks become idle after one second. */
    for (Start = GetTickCount(); GetTickCount() - Start < 2500;)
    {
        for (i = 0; i < Hot; ++i)
            Use(Blocks[i]);
        if (!WaitIdle() || !Progress("idle step", 0, 1))
            goto Done;
        Sleep(10);
    }
    PrintResidency(Blocks, Hot, Count);

    /* Every cold block comes back while the hot ones stay in use. */
    for (i = Hot; i < Count; ++i)
    {
        for (j = 0; j < Hot; ++j)
            Use(Blocks[j]);
        if (!Verify(Blocks[i], i) || !Progress("compared", i - Hot + 1, Count - Hot))
            goto Done;
    }
    PrintResidency(Blocks, Hot, Count);
    for (i = 0; i < Hot; ++i)
        if (!Verify(Blocks[i], i))
            goto Done;

Done:
    for (i = 0; i < Count; ++i)
        if (Blocks[i].Resource)
            Blocks[i].Resource->Release();
    free(Blocks);
    for (i = 0; i < 2; ++i)
    {
        if (Upload[i])
            Upload[i]->Release();
        if (Readback[i])
            Readback[i]->Release();
        if (Scratch[i])
            Scratch[i]->Release();
    }
    Ctx->ClearState();
    Ctx->Flush();
}

/* ---------------------------------------------------------------- budget -- */

struct Shared
{
    UINT Bytes;                 /* what the child should hold */
    volatile LONG Ready, Release;
    char Error[128];            /* set by a child that exits with 1 */
};

static D3DKMT_HANDLE KmtAdapter;
static PFND3DKMT_QUERYVIDEOMEMORYINFO QueryBudget;

static NTSTATUS Ask(HANDLE Process, D3DKMT_QUERYVIDEOMEMORYINFO *Info)
{
    memset(Info, 0, sizeof(*Info));
    Info->hProcess = Process;
    Info->hAdapter = KmtAdapter;
    Info->MemorySegmentGroup = D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL;
    return QueryBudget(Info);
}

static bool AskSelf(D3DKMT_QUERYVIDEOMEMORYINFO *Info)
{
    NTSTATUS Status = Ask(NULL, Info);

    StepStart = (LONG)GetTickCount();
    return Status >= 0 || Finish(FAILED, "D3DKMTQueryVideoMemoryInfo returned 0x%08lx", (ULONG)Status);
}

/* Ends the other process even if one of its GPU calls never returns. */
static DWORD WINAPI ChildWatchdog(void *)
{
    Sleep(CHILD_TIMEOUT + STEP_TIMEOUT);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}

/* The other process: hold memory and use it until the parent has read its budget. */
static int Child(const char *Argument)
{
    HANDLE Mapping = (HANDLE)(ULONG_PTR)strtoul(Argument, NULL, 16);
    Shared *State = (Shared *)MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
    static Block Blocks[64];
    DWORD Start = GetTickCount();
    UINT Count, i;

    if (State == NULL)
        return 2;
    HANDLE Thread = CreateThread(NULL, 0, ChildWatchdog, NULL, 0, NULL);
    if (Thread == NULL)
    {
        _snprintf(State->Error, sizeof(State->Error) - 1, "no watchdog (error %lu)", GetLastError());
        return 1;
    }
    CloseHandle(Thread);
    Count = MIN(State->Bytes / BLOCK_BYTES, (UINT)ARRAYSIZE(Blocks));
    if (OpenDevice() && CreateStaging())
        for (i = 0; i < Count && CreateBlock(Blocks[i], KIND_BUFFER, i + 1); ++i)
            ;
    while (Result == PASSED && !State->Release && GetTickCount() - Start < CHILD_TIMEOUT)
    {
        for (i = 0; i < Count; ++i)
            Use(Blocks[i]);
        if (WaitIdle())
            InterlockedExchange(&State->Ready, 1);
        Sleep(20);
    }
    if (Result == PASSED)
        return 0;
    _snprintf(State->Error, sizeof(State->Error) - 1, "%s", Message);
    return 1;
}

static bool StartChild(HANDLE Mapping, HANDLE *Process)
{
    STARTUPINFOA Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Info = {};
    char Path[MAX_PATH] = "", Command[MAX_PATH + 32];

    GetModuleFileNameA(NULL, Path, sizeof(Path) - 1);
    _snprintf(Command, sizeof(Command) - 1, "\"%s\" -child %lx", Path, (ULONG)(ULONG_PTR)Mapping);
    Command[sizeof(Command) - 1] = 0;
    if (!CreateProcessA(Path, Command, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Info))
        return Finish(FAILED, "CreateProcess failed (error %lu)", GetLastError());
    CloseHandle(Info.hThread);
    *Process = Info.hProcess;
    return true;
}

/*
 * See DxgkResidencyCoreBudgetReport: the budget is what the other processes left of the
 * segments, but at least an equal share and at least the reservation of the process.
 */
static void CheckBudget(HANDLE Process, PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION Reserve,
                        const D3DKMT_QUERYVIDEOMEMORYINFO &Before, D3DKMT_QUERYVIDEOMEMORYINFO *After)
{
    const UINT64 Slack = 8 * MIB;   /* for the desktop */
    D3DKMT_QUERYVIDEOMEMORYINFO Other, Reserved;
    D3DKMT_CHANGEVIDEOMEMORYRESERVATION Change = {};
    NTSTATUS Status;

    Status = Ask(Process, &Other);
    if (Status < 0)
    {
        Finish(FAILED, "D3DKMTQueryVideoMemoryInfo for the other process returned 0x%08lx", (ULONG)Status);
        return;
    }
    if (!AskSelf(After))
        return;
    Print("  budget %I64u KiB, %I64u KiB while another process has %I64u KiB", Before.Budget / 1024,
          After->Budget / 1024, Other.CurrentUsage / 1024);
    if (Other.CurrentUsage < BLOCK_BYTES)
    {
        Finish(SKIPPED, "the blocks of the other process are not in the memory that the budget counts");
        return;
    }
    if (After->Budget >= Before.Budget)
    {
        Finish(FAILED, "the budget did not shrink: %I64u KiB, was %I64u KiB", After->Budget / 1024,
               Before.Budget / 1024);
        return;
    }
    /* One more process at most halves an equal share. */
    if (After->Budget + Other.CurrentUsage + Slack < Before.Budget && After->Budget < Before.Budget / 2)
    {
        Finish(FAILED, "the budget shrank by %I64u KiB, more than the other process has",
               (Before.Budget - After->Budget) / 1024);
        return;
    }

    /* Ask for more than the budget. The budget must follow. */
    Change.hAdapter = KmtAdapter;
    Change.MemorySegmentGroup = D3DKMT_MEMORY_SEGMENT_GROUP_LOCAL;
    Change.Reservation = After->Budget + (After->AvailableForReservation - After->Budget) / 2;
    if (Reserve == NULL || After->AvailableForReservation <= After->Budget)
    {
        Print("  reservation not checked");
        return;
    }
    Status = Reserve(&Change);
    if (Status == NOT_SUPPORTED || Status == NOT_IMPLEMENTED)
    {
        Print("  reservation not checked: 0x%08lx", (ULONG)Status);
        return;
    }
    if (Status < 0)
    {
        Finish(FAILED, "D3DKMTChangeVideoMemoryReservation returned 0x%08lx", (ULONG)Status);
        return;
    }
    if (AskSelf(&Reserved) && Reserved.Budget < Change.Reservation)
        Finish(FAILED, "the budget is %I64u KiB with a reservation of %I64u KiB", Reserved.Budget / 1024,
               (UINT64)Change.Reservation / 1024);
    Change.Reservation = Before.CurrentReservation;
    Reserve(&Change);
}

static void Budget(void)
{
    HMODULE Gdi32 = LoadLibraryA("gdi32.dll");
    PFND3DKMT_OPENADAPTERFROMLUID Open =
        (PFND3DKMT_OPENADAPTERFROMLUID)(void *)GetProcAddress(Gdi32, "D3DKMTOpenAdapterFromLuid");
    PFND3DKMT_CLOSEADAPTER Close = (PFND3DKMT_CLOSEADAPTER)(void *)GetProcAddress(Gdi32, "D3DKMTCloseAdapter");
    PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION Reserve = (PFND3DKMT_CHANGEVIDEOMEMORYRESERVATION)(void *)
        GetProcAddress(Gdi32, "D3DKMTChangeVideoMemoryReservation");
    SECURITY_ATTRIBUTES Inherit = {sizeof(Inherit), NULL, TRUE};
    D3DKMT_OPENADAPTERFROMLUID Adapter = {};
    D3DKMT_CLOSEADAPTER Closed = {};
    D3DKMT_QUERYVIDEOMEMORYINFO Before, After = {}, Last;
    HANDLE Mapping = NULL, Process = NULL;
    Shared *State = NULL;
    DWORD Start;
    NTSTATUS Status;

    QueryBudget = (PFND3DKMT_QUERYVIDEOMEMORYINFO)(void *)GetProcAddress(Gdi32, "D3DKMTQueryVideoMemoryInfo");
    if (!Open || !Close || !QueryBudget)
    {
        Finish(SKIPPED, "gdi32.dll has no D3DKMTQueryVideoMemoryInfo");
        return;
    }
    Adapter.AdapterLuid = Desc.AdapterLuid;
    Status = Open(&Adapter);
    if (Status < 0)
    {
        Finish(FAILED, "D3DKMTOpenAdapterFromLuid returned 0x%08lx", (ULONG)Status);
        return;
    }
    KmtAdapter = Adapter.hAdapter;
    Status = Ask(NULL, &Before);
    if (Status == NOT_SUPPORTED || Status == NOT_IMPLEMENTED)
    {
        Finish(SKIPPED, "the driver has no video memory budget (0x%08lx)", (ULONG)Status);
        goto Done;
    }
    if (!AskSelf(&Before))
        goto Done;
    if (Before.Budget < 4 * BLOCK_BYTES)
    {
        Finish(SKIPPED, "only %I64u KiB of local video memory in the budget", Before.Budget / 1024);
        goto Done;
    }

    Mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, &Inherit, PAGE_READWRITE, 0, sizeof(Shared), NULL);
    State = Mapping ? (Shared *)MapViewOfFile(Mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)) : NULL;
    if (State == NULL)
    {
        Finish(FAILED, "no shared memory (error %lu)", GetLastError());
        goto Done;
    }
    State->Bytes = (UINT)MIN(Before.Budget / 2, (UINT64)(128 * MIB));
    if (!StartChild(Mapping, &Process))
        goto Done;
    while (!State->Ready && WaitForSingleObject(Process, 50) == WAIT_TIMEOUT)
        ;   /* the child or the watchdog ends this */
    if (State->Ready)
        CheckBudget(Process, Reserve, Before, &After);
    else
        Finish(FAILED, "the other process failed: %.120s", State->Error[0] ? State->Error : "no message");
    InterlockedExchange(&State->Release, 1);
    StepStart = (LONG)GetTickCount();
    if (WaitForSingleObject(Process, 30000) != WAIT_OBJECT_0)
    {
        TerminateProcess(Process, 3);
        Finish(FAILED, "the other process did not exit");
    }
    else
    {
        DWORD Code = 1;

        if (!GetExitCodeProcess(Process, &Code) || Code != 0)
            Finish(FAILED, "the other process failed (exit code %lu): %.120s", Code,
                   State->Error[0] ? State->Error : "no message");
    }

    /* The driver frees the memory of an ended process a little later. */
    Start = GetTickCount();
    while (Result == PASSED && AskSelf(&Last) && Last.Budget <= After.Budget)
    {
        if (GetTickCount() - Start > 15000)
            Finish(FAILED, "the budget stays at %I64u KiB after the end of the other process", Last.Budget / 1024);
        Sleep(100);
    }

Done:
    if (Process)
        CloseHandle(Process);
    if (State)
        UnmapViewOfFile(State);
    if (Mapping)
        CloseHandle(Mapping);
    Closed.hAdapter = KmtAdapter;
    Close(&Closed);
}

/* ---------------------------------------------------------------- runner -- */

static const struct
{
    const char *Name;
    void (*Run)(void);
    const char *What;
} Cases[] =
{
    /* The budget case first: it is short, and the desktop still has its memory. */
    {"budget", Budget, "the reported budget shrinks while another process holds video memory"},
    {"pressure", Pressure, "more textures and buffers than the RAM pool and the VRAM keep their data"},
};

static void Usage(void)
{
    puts("ps4memtest [options] [case]...\n"
         "Without names every case runs.\n"
         "  -list             list the cases\n"
         "  -skip NAME        leave out a case\n"
         "  -log FILE         default C:\\PS4-Tests\\ps4memtest-" ARCH ".log\n"
         "Exit code: 0 no failure, 1 failures, 2 cannot run, 3 hang.");
}

static void OpenLog(const char *Name)
{
    char Path[MAX_PATH] = "C:\\PS4-Tests\\ps4memtest-" ARCH ".log";

    if (Name)
        _snprintf(Path, sizeof(Path) - 1, "%s", Name);
    else
        CreateDirectoryA("C:\\PS4-Tests", NULL);
    /* Appending keeps the log of a run that hung. */
    Log = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL, NULL);
    Print("=== ps4memtest " ARCH " ===");
    Print(Log != INVALID_HANDLE_VALUE ? "Log: %s" : "Log: cannot write %s", Path);
}

/* gpu-session.py looks for the path of ps4d3d11.dll in this form. */
static void DescribeDevice(void)
{
    char Path[MAX_PATH] = "";
    HMODULE Module = GetModuleHandleA("ps4d3d11.dll");

    if (Module)
        GetModuleFileNameA(Module, Path, sizeof(Path) - 1);
    Print("Adapter: %ls (%04x:%04x)", Desc.Description, Desc.VendorId, Desc.DeviceId);
    Print("  ps4d3d11.dll: %s", Module ? Path : "not loaded");
}

int main(int argc, char **argv)
{
    const char *LogName = NULL;
    bool Named = false, Selected[ARRAYSIZE(Cases)] = {}, Skipped[ARRAYSIZE(Cases)] = {};
    UINT Count[3] = {};

    if (argc == 3 && !strcmp(argv[1], "-child"))
        return Child(argv[2]);
    for (int i = 1; i < argc; ++i)
    {
        const bool Skip = !strcmp(argv[i], "-skip") && i + 1 < argc;
        bool Found = false;

        if (!strcmp(argv[i], "-list"))
        {
            for (UINT c = 0; c < ARRAYSIZE(Cases); ++c)
                printf("%-10s %s\n", Cases[c].Name, Cases[c].What);
            return 0;
        }
        if (!strcmp(argv[i], "-log") && i + 1 < argc)
        {
            LogName = argv[++i];
            continue;
        }
        if (Skip)
            ++i;
        else
            Named = true;
        for (UINT c = 0; c < ARRAYSIZE(Cases); ++c)
        {
            if (!strcmp(argv[i], Cases[c].Name))
            {
                (Skip ? Skipped : Selected)[c] = true;
                Found = true;
            }
        }
        /* The session scripts may pass the -skip names of the other programs too. */
        if (!Found && !Skip)
        {
            Usage();
            return 2;
        }
    }

    OpenLog(LogName);
    StepStart = (LONG)GetTickCount();
    CaseName = "(device creation)";
    CloseHandle(CreateThread(NULL, 0, Watchdog, NULL, 0, NULL));
    if (!OpenDevice())
    {
        Print("FATAL: %s", Message);
        return 2;
    }
    DescribeDevice();
    for (UINT c = 0; c < ARRAYSIZE(Cases); ++c)
    {
        if (Skipped[c] || (Named && !Selected[c]))
            continue;
        Result = PASSED;
        Message[0] = 0;
        CaseStart = LastPrint = GetTickCount();
        StepStart = (LONG)CaseStart;
        CaseName = Cases[c].Name;
        Print("RUN  %s", Cases[c].Name);
        Cases[c].Run();
        CaseName = NULL;
        if (Result == PASSED)
            Print("PASS %s (%lu ms)", Cases[c].Name, GetTickCount() - CaseStart);
        else
            Print("%s %s: %s", Result == SKIPPED ? "SKIP" : "FAIL", Cases[c].Name, Message);
        if (Result == HUNG)
            return 3;
        ++Count[Result];
    }
    Print("SUMMARY %s: %u passed, %u failed, %u skipped",
          Count[FAILED] ? "FAIL" : Count[PASSED] ? "OK" : "NOTHING PASSED", Count[PASSED], Count[FAILED],
          Count[SKIPPED]);
    return Count[FAILED] ? 1 : 0;
}
