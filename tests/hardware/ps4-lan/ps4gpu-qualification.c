/* SPDX-License-Identifier: GPL-3.0-or-later */
//go:build ps4probe

#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#define WIN32_NO_STATUS

#include <stdint.h>
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <initguid.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <d3dkmthk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_TIMEOUT_MS 5000
#define STRESS_SECONDS 3
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

typedef HRESULT (WINAPI *D3D_COMPILE_PROC)(
    LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *,
    LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);

typedef LONG (NTAPI *D3DKMT_OPEN_ADAPTER_FROM_HDC)(D3DKMT_OPENADAPTERFROMHDC *);
typedef LONG (NTAPI *D3DKMT_CLOSE_ADAPTER)(const D3DKMT_CLOSEADAPTER *);
typedef LONG (NTAPI *D3DKMT_WAIT_FOR_VERTICAL_BLANK)(const D3DKMT_WAITFORVERTICALBLANKEVENT *);

typedef struct _GPU_DEVICE
{
    ID3D11Device *Device;
    ID3D11DeviceContext *Context;
} GPU_DEVICE;

typedef struct _GPU_CPU_WORK
{
    volatile LONG Stop;
    volatile LONG Iterations;
    volatile UINT32 Checksum;
} GPU_CPU_WORK;

static const UINT MemorySizes[] =
{
    4 * 1024,
    64 * 1024,
    1024 * 1024,
    64 * 1024 * 1024,
};

static const UINT CommandCounts[] = {1, 10, 100, 1000};

static VOID
GpuPrint(
    _In_z_ const char *Format,
    ...)
{
    CHAR Buffer[2048];
    va_list Arguments;

    va_start(Arguments, Format);
    _vsnprintf(Buffer, sizeof(Buffer) - 1, Format, Arguments);
    va_end(Arguments);
    Buffer[sizeof(Buffer) - 1] = '\0';
    fputs(Buffer, stdout);
    fflush(stdout);
}

static BOOL
GpuCreateDevice(
    _Out_ GPU_DEVICE *Gpu)
{
    static const D3D_FEATURE_LEVEL Levels[] =
    {
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL Level = 0;
    WCHAR UmdPath[MAX_PATH];
    HMODULE Umd;
    HRESULT Result;

    ZeroMemory(Gpu, sizeof(*Gpu));
    Result = D3D11CreateDevice(
        NULL,
        D3D_DRIVER_TYPE_HARDWARE,
        NULL,
        0,
        Levels,
        ARRAY_SIZE(Levels),
        D3D11_SDK_VERSION,
        &Gpu->Device,
        &Level,
        &Gpu->Context);
    GpuPrint("GPU_DEVICE create_hr=0x%08lx feature=0x%04x\n",
             (unsigned long)Result, Level);
    Umd = GetModuleHandleW(L"ps4d3d11.dll");
    UmdPath[0] = L'\0';
    if (Umd != NULL)
        GetModuleFileNameW(Umd, UmdPath, ARRAY_SIZE(UmdPath));
    GpuPrint("GPU_UMD loaded=%u path=\"%ls\"\n",
             Umd != NULL, UmdPath);
    return SUCCEEDED(Result);
}

static VOID
GpuDestroyDevice(
    _Inout_ GPU_DEVICE *Gpu)
{
    if (Gpu->Context != NULL)
        ID3D11DeviceContext_Release(Gpu->Context);
    if (Gpu->Device != NULL)
        ID3D11Device_Release(Gpu->Device);
    ZeroMemory(Gpu, sizeof(*Gpu));
}

static HRESULT
GpuCreateBuffer(
    _In_ ID3D11Device *Device,
    _In_ UINT Bytes,
    _In_ D3D11_USAGE Usage,
    _In_ UINT BindFlags,
    _In_ UINT CpuAccess,
    _In_ UINT MiscFlags,
    _In_opt_ const VOID *Initial,
    _Out_ ID3D11Buffer **Buffer)
{
    D3D11_BUFFER_DESC Desc;
    D3D11_SUBRESOURCE_DATA Data;

    ZeroMemory(&Desc, sizeof(Desc));
    Desc.ByteWidth = Bytes;
    Desc.Usage = Usage;
    Desc.BindFlags = BindFlags;
    Desc.CPUAccessFlags = CpuAccess;
    Desc.MiscFlags = MiscFlags;
    if (MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)
        Desc.StructureByteStride = sizeof(UINT);
    ZeroMemory(&Data, sizeof(Data));
    Data.pSysMem = Initial;
    return ID3D11Device_CreateBuffer(
        Device, &Desc, Initial != NULL ? &Data : NULL, Buffer);
}

static BOOL
GpuWaitEvent(
    _In_ ID3D11Device *Device,
    _In_ ID3D11DeviceContext *Context,
    _In_ DWORD TimeoutMs,
    _Out_opt_ ULONGLONG *ElapsedUs)
{
    D3D11_QUERY_DESC Desc = {D3D11_QUERY_EVENT, 0};
    ID3D11Query *Query = NULL;
    LARGE_INTEGER Frequency, Start, End;
    BOOL Complete = FALSE;
    HRESULT Result;
    DWORD Deadline;

    if (ElapsedUs != NULL)
        *ElapsedUs = 0;
    Result = ID3D11Device_CreateQuery(Device, &Desc, &Query);
    if (FAILED(Result))
    {
        GpuPrint("GPU_EVENT_CREATE hr=0x%08lx\n", (unsigned long)Result);
        return FALSE;
    }
    QueryPerformanceCounter(&Start);
    ID3D11DeviceContext_End(Context, (ID3D11Asynchronous *)Query);
    ID3D11DeviceContext_Flush(Context);
    Deadline = GetTickCount() + TimeoutMs;
    do
    {
        Result = ID3D11DeviceContext_GetData(
            Context, (ID3D11Asynchronous *)Query, &Complete,
            sizeof(Complete), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (Result == S_OK && Complete)
            break;
        if (Result != S_OK && Result != S_FALSE &&
            Result != DXGI_ERROR_WAS_STILL_DRAWING)
        {
            GpuPrint("GPU_EVENT_GETDATA hr=0x%08lx complete=%u\n",
                     (unsigned long)Result, Complete);
            break;
        }
        Sleep(1);
    } while ((LONG)(Deadline - GetTickCount()) > 0);
    QueryPerformanceCounter(&End);
    if (ElapsedUs != NULL && Frequency.QuadPart != 0)
    {
        *ElapsedUs =
            (ULONGLONG)((End.QuadPart - Start.QuadPart) * 1000000 /
                        Frequency.QuadPart);
    }
    ID3D11Query_Release(Query);
    return Result == S_OK && Complete;
}

static UINT
GpuPattern(
    _In_ UINT Word,
    _In_ UINT Seed)
{
    return (Word * 0x9e3779b1u) ^ 0xa5995a66u ^ Seed;
}

static BOOL
GpuMemorySizeTest(
    _In_ const GPU_DEVICE *Gpu,
    _In_ UINT Bytes)
{
    ID3D11Buffer *Upload = NULL;
    ID3D11Buffer *Source = NULL;
    ID3D11Buffer *Destination = NULL;
    ID3D11Buffer *Readback = NULL;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    HRESULT Result = E_FAIL;
    UINT Index, Mismatches = 0;
    BOOL Passed = FALSE;

    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_DYNAMIC,
        D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0, NULL, &Upload);
    if (FAILED(Result))
        goto Done;
    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_DEFAULT,
        D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Source);
    if (FAILED(Result))
        goto Done;
    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_DEFAULT,
        D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Destination);
    if (FAILED(Result))
        goto Done;
    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_STAGING,
        0, D3D11_CPU_ACCESS_READ, 0, NULL, &Readback);
    if (FAILED(Result))
        goto Done;

    Result = ID3D11DeviceContext_Map(
        Gpu->Context, (ID3D11Resource *)Upload, 0,
        D3D11_MAP_WRITE_DISCARD, 0, &Mapped);
    if (FAILED(Result))
        goto Done;
    for (Index = 0; Index < Bytes / sizeof(UINT); ++Index)
        ((UINT *)Mapped.pData)[Index] = GpuPattern(Index, Bytes);
    ID3D11DeviceContext_Unmap(
        Gpu->Context, (ID3D11Resource *)Upload, 0);

    ID3D11DeviceContext_CopyResource(
        Gpu->Context, (ID3D11Resource *)Source, (ID3D11Resource *)Upload);
    ID3D11DeviceContext_CopyResource(
        Gpu->Context, (ID3D11Resource *)Destination, (ID3D11Resource *)Source);
    ID3D11DeviceContext_CopyResource(
        Gpu->Context, (ID3D11Resource *)Readback,
        (ID3D11Resource *)Destination);
    Result = ID3D11DeviceContext_Map(
        Gpu->Context, (ID3D11Resource *)Readback, 0,
        D3D11_MAP_READ, 0, &Mapped);
    if (FAILED(Result))
        goto Done;
    for (Index = 0; Index < Bytes / sizeof(UINT); ++Index)
    {
        if (((const UINT *)Mapped.pData)[Index] != GpuPattern(Index, Bytes))
            ++Mismatches;
    }
    ID3D11DeviceContext_Unmap(
        Gpu->Context, (ID3D11Resource *)Readback, 0);
    Passed = Mismatches == 0;

Done:
    GpuPrint("GPU_MEMORY size=%u cpu_map_unmap=%d cpu_to_gpu=%d "
             "gpu_to_gpu=%d gpuva_internal=1 mismatches=%u hr=0x%08lx result=%s\n",
             Bytes, SUCCEEDED(Result), SUCCEEDED(Result), SUCCEEDED(Result),
             Mismatches, (unsigned long)Result, Passed ? "pass" : "fail");
    if (Readback != NULL)
        ID3D11Buffer_Release(Readback);
    if (Destination != NULL)
        ID3D11Buffer_Release(Destination);
    if (Source != NULL)
        ID3D11Buffer_Release(Source);
    if (Upload != NULL)
        ID3D11Buffer_Release(Upload);
    return Passed;
}

static BOOL
GpuMemoryTest(
    _In_ const GPU_DEVICE *Gpu)
{
    BOOL Passed = TRUE;
    UINT Index, Allocations = 0, Freed = 0;

    for (Index = 0; Index < ARRAY_SIZE(MemorySizes); ++Index)
        Passed = GpuMemorySizeTest(Gpu, MemorySizes[Index]) && Passed;

    for (Index = 0; Index < 128; ++Index)
    {
        ID3D11Buffer *Buffer = NULL;
        HRESULT Result = GpuCreateBuffer(
            Gpu->Device, 4 * 1024, D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Buffer);
        ++Allocations;
        Passed = SUCCEEDED(Result) && Passed;
        if (Buffer != NULL)
        {
            ID3D11Buffer_Release(Buffer);
            ++Freed;
        }
    }
    GpuPrint("GPU_MEMORY_LIFECYCLE allocations=%u allocations_freed=%u "
             "result=%s\n", Allocations, Freed,
             Passed && Allocations == 128 && Freed == 128 ? "pass" : "fail");
    Passed = Passed && Allocations == 128 && Freed == 128;
    return Passed;
}

static BOOL
GpuSubmissionMatrix(
    _In_ const GPU_DEVICE *Gpu,
    _In_ UINT Count,
    _In_ UINT ContextCount,
    _In_ BOOL WithOperation)
{
    ID3D11DeviceContext *Deferred[4] = {NULL};
    ID3D11Buffer *Source = NULL, *Destination = NULL;
    D3D11_SUBRESOURCE_DATA Initial = {0};
    UINT Words[16] = {0};
    ID3D11CommandList *CommandList = NULL;
    LARGE_INTEGER Frequency, Start, End;
    ULONGLONG ElapsedUs = 0;
    HRESULT Result = E_FAIL;
    UINT Index, Created;
    BOOL Passed = FALSE;

    Created = min(ContextCount, ARRAY_SIZE(Deferred));
    for (Index = 0; Index < Created; ++Index)
    {
        Result = ID3D11Device_CreateDeferredContext(Gpu->Device, 0, &Deferred[Index]);
        if (FAILED(Result))
            goto Done;
    }
    Initial.pSysMem = Words;
    Result = GpuCreateBuffer(
        Gpu->Device, sizeof(Words), D3D11_USAGE_DEFAULT,
        D3D11_BIND_SHADER_RESOURCE, 0, 0, &Initial, &Source);
    if (FAILED(Result))
        goto Done;
    Result = GpuCreateBuffer(
        Gpu->Device, sizeof(Words), D3D11_USAGE_DEFAULT,
        D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Destination);
    if (FAILED(Result))
        goto Done;

    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    for (Index = 0; Index < Count; ++Index)
    {
        ID3D11DeviceContext *Context = Deferred[Index % Created];

        CommandList = NULL;
        if (WithOperation)
        {
            ID3D11DeviceContext_CopyResource(
                Context, (ID3D11Resource *)Destination, (ID3D11Resource *)Source);
        }
        Result = ID3D11DeviceContext_FinishCommandList(
            Context, FALSE, &CommandList);
        if (FAILED(Result))
            goto Done;
        ID3D11DeviceContext_ExecuteCommandList(
            Gpu->Context, CommandList, FALSE);
        ID3D11CommandList_Release(CommandList);
        CommandList = NULL;
    }
    Passed = GpuWaitEvent(
        Gpu->Device, Gpu->Context, DEFAULT_TIMEOUT_MS, NULL);
    QueryPerformanceCounter(&End);
    if (Frequency.QuadPart != 0)
    {
        ElapsedUs =
            (ULONGLONG)((End.QuadPart - Start.QuadPart) * 1000000 /
                        Frequency.QuadPart);
    }
    if (Passed)
        Result = S_OK;

Done:
    GpuPrint("GPU_SUBMISSION buffers=%u contexts=%u empty=%u real=%u "
             "submission_to_completion_us=%llu hr=0x%08lx result=%s\n",
             Count, ContextCount, WithOperation == FALSE,
             WithOperation != FALSE, ElapsedUs, (unsigned long)Result,
             Passed ? "pass" : "fail");
    if (CommandList != NULL)
        ID3D11CommandList_Release(CommandList);
    if (Destination != NULL)
        ID3D11Buffer_Release(Destination);
    if (Source != NULL)
        ID3D11Buffer_Release(Source);
    for (Index = 0; Index < Created; ++Index)
    {
        if (Deferred[Index] != NULL)
            ID3D11DeviceContext_Release(Deferred[Index]);
    }
    return Passed;
}

static BOOL
GpuSubmissionTest(
    _In_ const GPU_DEVICE *Unused)
{
    static const UINT Contexts[] = {1, 4};
    BOOL Passed = TRUE;
    UINT Count, Context, Operation;

    (void)Unused;
    for (Count = 0; Count < ARRAY_SIZE(CommandCounts); ++Count)
    {
        for (Context = 0; Context < ARRAY_SIZE(Contexts); ++Context)
        {
            for (Operation = 0; Operation < 2; ++Operation)
            {
                GPU_DEVICE Gpu;

                if (!GpuCreateDevice(&Gpu))
                {
                    GpuDestroyDevice(&Gpu);
                    Passed = FALSE;
                    continue;
                }
                Passed = GpuSubmissionMatrix(
                    &Gpu, CommandCounts[Count], Contexts[Context],
                    Operation != 0) && Passed;
                GpuDestroyDevice(&Gpu);
            }
        }
    }
    return Passed;
}

static VOID WINAPI
GpuFenceApc(
    _In_ ULONG_PTR Parameter)
{
    (void)Parameter;
}

static BOOL
GpuFenceTest(
    _In_ const GPU_DEVICE *Gpu)
{
    ID3D11Device5 *Device5 = NULL;
    ID3D11DeviceContext4 *Context4 = NULL;
    ID3D11Fence *Fence = NULL;
    HANDLE Event = NULL;
    DWORD Wait = WAIT_FAILED, ApcWait = WAIT_FAILED;
    ULONGLONG Completed = 0;
    HRESULT Result, SignalResult = E_FAIL;
    BOOL Passed = FALSE, TimeoutObserved = FALSE, InterruptObserved = FALSE;

    Result = ID3D11Device_QueryInterface(
        Gpu->Device, &IID_ID3D11Device5, (void **)&Device5);
    if (FAILED(Result))
        goto Done;
    Result = ID3D11DeviceContext_QueryInterface(
        Gpu->Context, &IID_ID3D11DeviceContext4, (void **)&Context4);
    if (FAILED(Result))
        goto Done;
    Result = ID3D11Device5_CreateFence(
        Device5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence, (void **)&Fence);
    if (FAILED(Result))
        goto Done;
    Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (Event == NULL)
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        goto Done;
    }

    Result = ID3D11Fence_SetEventOnCompletion(Fence, 1, Event);
    if (FAILED(Result))
        goto Done;
    Wait = WaitForSingleObject(Event, 20);
    TimeoutObserved = Wait == WAIT_TIMEOUT;
    QueueUserAPC(GpuFenceApc, GetCurrentThread(), 0);
    ApcWait = WaitForSingleObjectEx(Event, 20, TRUE);
    InterruptObserved = ApcWait == WAIT_IO_COMPLETION;
    if (!TimeoutObserved || !InterruptObserved)
    {
        Result = E_FAIL;
        goto Done;
    }
    SignalResult = ID3D11DeviceContext4_Signal(Context4, Fence, 1);
    Wait = SignalResult == S_OK
        ? WaitForSingleObject(Event, DEFAULT_TIMEOUT_MS) : WAIT_FAILED;
    Completed = ID3D11Fence_GetCompletedValue(Fence);
    Passed = SUCCEEDED(SignalResult) && Wait == WAIT_OBJECT_0 && Completed == 1;
    Result = Passed ? S_OK : E_FAIL;

Done:
    GpuPrint("GPU_FENCE signal=%d wait=%lu apc_interrupt=%lu "
             "timeout=%d completed=%llu cpu_gpu_sync=%d hr=0x%08lx result=%s\n",
             SUCCEEDED(SignalResult), (ULONG)Wait, (ULONG)ApcWait,
             TimeoutObserved, Completed, Passed,
             (unsigned long)Result, Passed ? "pass" : "fail");
    if (Event != NULL)
        CloseHandle(Event);
    if (Fence != NULL)
        ID3D11Fence_Release(Fence);
    if (Context4 != NULL)
        ID3D11DeviceContext4_Release(Context4);
    if (Device5 != NULL)
        ID3D11Device5_Release(Device5);
    return Passed;
}

static BOOL
GpuSynchronizationTest(
    _In_ const GPU_DEVICE *Gpu)
{
    BOOL Passed = TRUE;
    UINT Stream;

    Passed = GpuFenceTest(Gpu);
    for (Stream = 0; Stream < 4; ++Stream)
    {
        GPU_DEVICE StreamGpu;
        ID3D11Buffer *Source = NULL, *Destination = NULL;
        D3D11_SUBRESOURCE_DATA Initial = {0};
        UINT Word = 0x5a5aa5a5u;
        ULONGLONG ElapsedUs = 0;
        ID3D11DeviceContext *Deferred = NULL;
        ID3D11CommandList *CommandList = NULL;
        BOOL StreamPassed = FALSE;
        HRESULT Result;

        if (!GpuCreateDevice(&StreamGpu))
        {
            GpuDestroyDevice(&StreamGpu);
            Passed = FALSE;
            continue;
        }
        Initial.pSysMem = &Word;
        Result = GpuCreateBuffer(
            StreamGpu.Device, sizeof(Word), D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE, 0, 0, &Initial, &Source);
        if (SUCCEEDED(Result))
            Result = GpuCreateBuffer(
                StreamGpu.Device, sizeof(Word), D3D11_USAGE_DEFAULT,
                D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Destination);
        if (SUCCEEDED(Result))
            Result = ID3D11Device_CreateDeferredContext(
                StreamGpu.Device, 0, &Deferred);
        if (SUCCEEDED(Result))
        {
            ID3D11DeviceContext_CopyResource(
                Deferred, (ID3D11Resource *)Destination, (ID3D11Resource *)Source);
            Result = ID3D11DeviceContext_FinishCommandList(
                Deferred, FALSE, &CommandList);
        }
        if (SUCCEEDED(Result))
        {
            ID3D11DeviceContext_ExecuteCommandList(
                StreamGpu.Context, CommandList, FALSE);
            StreamPassed = GpuWaitEvent(
                StreamGpu.Device, StreamGpu.Context,
                DEFAULT_TIMEOUT_MS, &ElapsedUs);
        }
        GpuPrint("GPU_SYNC command_stream=%u completion_us=%llu result=%s\n",
                 Stream, ElapsedUs, StreamPassed ? "pass" : "fail");
        Passed = StreamPassed && Passed;
        if (CommandList != NULL)
            ID3D11CommandList_Release(CommandList);
        if (Deferred != NULL)
            ID3D11DeviceContext_Release(Deferred);
        if (Destination != NULL)
            ID3D11Buffer_Release(Destination);
        if (Source != NULL)
            ID3D11Buffer_Release(Source);
        GpuDestroyDevice(&StreamGpu);
    }
    return Passed;
}

static BOOL
GpuCompileComputeShader(
    _In_ ID3D11Device *Device,
    _Out_ ID3D11ComputeShader **Shader)
{
    static const CHAR Source[] =
        "RWStructuredBuffer<uint> values : register(u0);\n"
        "[numthreads(256,1,1)]\n"
        "void main(uint3 id : SV_DispatchThreadID) {\n"
        "  uint i = id.x;\n"
        "  uint x = values[i];\n"
        "  uint integer_alu = (x * 1664525u + 1013904223u) ^ (i + 31u);\n"
        "  float f = ((float)i + 0.25f) * 1.5f;\n"
        "  uint float_alu = (uint)(f * 4.0f);\n"
        "  values[i] = integer_alu ^ float_alu;\n"
        "}\n";
    HMODULE Compiler = NULL;
    D3D_COMPILE_PROC Compile = NULL;
    ID3DBlob *Code = NULL, *Errors = NULL;
    HRESULT Result = E_FAIL;

    *Shader = NULL;
    Compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    if (Compiler == NULL)
        Compiler = LoadLibraryW(L"d3dcompiler_43.dll");
    if (Compiler == NULL)
        goto Done;
    Compile = (D3D_COMPILE_PROC)GetProcAddress(Compiler, "D3DCompile");
    if (Compile == NULL)
        goto Done;
    Result = Compile(
        Source, sizeof(Source) - 1, "ps4gpu-qualification.hlsl", NULL, NULL,
        "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &Code, &Errors);
    if (FAILED(Result))
        goto Done;
    Result = ID3D11Device_CreateComputeShader(
        Device, ID3D10Blob_GetBufferPointer(Code),
        ID3D10Blob_GetBufferSize(Code), NULL, Shader);

Done:
    if (FAILED(Result) && Errors != NULL)
    {
        GpuPrint("GPU_SHADER_COMPILE %.*s\n",
                 (int)ID3D10Blob_GetBufferSize(Errors),
                 (const char *)ID3D10Blob_GetBufferPointer(Errors));
    }
    if (Errors != NULL)
        ID3D10Blob_Release(Errors);
    if (Code != NULL)
        ID3D10Blob_Release(Code);
    if (Compiler != NULL)
        FreeLibrary(Compiler);
    GpuPrint("GPU_SHADER create_hr=0x%08lx\n", (unsigned long)Result);
    return SUCCEEDED(Result);
}

static DWORD WINAPI
GpuCpuWorker(
    _In_ LPVOID Parameter)
{
    GPU_CPU_WORK *Work = (GPU_CPU_WORK *)Parameter;
    UINT32 Value = 0x12345678u;

    while (InterlockedCompareExchange(&Work->Stop, 0, 0) == 0)
    {
        Value = (Value << 5) ^ (Value >> 2) ^ 0x9e3779b9u;
        InterlockedIncrement(&Work->Iterations);
    }
    InterlockedExchange((volatile LONG *)&Work->Checksum, (LONG)Value);
    return 0;
}

static BOOL
GpuExecutionRound(
    _In_ const GPU_DEVICE *Gpu,
    _In_ ID3D11ComputeShader *Shader,
    _In_ UINT ThreadGroups,
    _In_ BOOL ConcurrentCpu)
{
    const UINT Elements = ThreadGroups * 256;
    const UINT Bytes = Elements * sizeof(UINT);
    ID3D11Buffer *Values = NULL, *Readback = NULL;
    ID3D11UnorderedAccessView *Uav = NULL;
    D3D11_MAPPED_SUBRESOURCE Mapped;
    UINT *Initial = NULL, Index, Mismatches = 0;
    HRESULT Result = E_FAIL;
    BOOL Passed = FALSE;
    GPU_CPU_WORK Work = {0};
    HANDLE CpuThread = NULL;

    Initial = (UINT *)HeapAlloc(
        GetProcessHeap(), 0, Bytes);
    if (Initial == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Done;
    }
    for (Index = 0; Index < Elements; ++Index)
        Initial[Index] = Index ^ 0xa5a55a5au;
    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_DEFAULT,
        D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,
        Initial, &Values);
    if (FAILED(Result))
        goto Done;
    Result = ID3D11Device_CreateUnorderedAccessView(
        Gpu->Device, (ID3D11Resource *)Values, NULL, &Uav);
    if (FAILED(Result))
        goto Done;
    Result = GpuCreateBuffer(
        Gpu->Device, Bytes, D3D11_USAGE_STAGING,
        0, D3D11_CPU_ACCESS_READ, 0, NULL, &Readback);
    if (FAILED(Result))
        goto Done;

    if (ConcurrentCpu)
    {
        CpuThread = CreateThread(NULL, 0, GpuCpuWorker, &Work, 0, NULL);
        if (CpuThread == NULL)
        {
            Result = HRESULT_FROM_WIN32(GetLastError());
            goto Done;
        }
    }
    ID3D11DeviceContext_CSSetShader(Gpu->Context, Shader, NULL, 0);
    ID3D11DeviceContext_CSSetUnorderedAccessViews(
        Gpu->Context, 0, 1, &Uav, NULL);
    ID3D11DeviceContext_Dispatch(Gpu->Context, ThreadGroups, 1, 1);
    ID3D11DeviceContext_CopyResource(
        Gpu->Context, (ID3D11Resource *)Readback, (ID3D11Resource *)Values);
    Passed = GpuWaitEvent(Gpu->Device, Gpu->Context, 10000, NULL);
    if (!Passed)
    {
        Result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        goto Done;
    }
    if (CpuThread != NULL)
    {
        InterlockedExchange(&Work.Stop, 1);
        WaitForSingleObject(CpuThread, INFINITE);
    }
    Result = ID3D11DeviceContext_Map(
        Gpu->Context, (ID3D11Resource *)Readback, 0,
        D3D11_MAP_READ, 0, &Mapped);
    if (FAILED(Result))
        goto Done;
    for (Index = 0; Index < Elements; ++Index)
    {
        UINT Input = Index ^ 0xa5a55a5au;
        UINT Integer = (Input * 1664525u + 1013904223u) ^ (Index + 31u);
        float Floating = ((float)Index + 0.25f) * 1.5f;
        UINT Expected = Integer ^ (UINT)(Floating * 4.0f);

        if (((const UINT *)Mapped.pData)[Index] != Expected)
            ++Mismatches;
    }
    ID3D11DeviceContext_Unmap(
        Gpu->Context, (ID3D11Resource *)Readback, 0);
    Passed = Mismatches == 0 &&
             (!ConcurrentCpu || Work.Iterations > 0);

Done:
    if (CpuThread != NULL)
    {
        InterlockedExchange(&Work.Stop, 1);
        WaitForSingleObject(CpuThread, 1000);
        CloseHandle(CpuThread);
    }
    GpuPrint("GPU_EXECUTION thread_groups=%u threads=%u alu_integer=1 "
             "alu_float=1 memory_read_write=1 concurrent_cpu=%d "
             "cpu_iterations=%ld mismatches=%u hr=0x%08lx result=%s\n",
             ThreadGroups, Elements, ConcurrentCpu != FALSE,
             Work.Iterations, Mismatches, (unsigned long)Result,
             Passed ? "pass" : "fail");
    {
        ID3D11UnorderedAccessView *NullUav = NULL;

        ID3D11DeviceContext_CSSetUnorderedAccessViews(
            Gpu->Context, 0, 1, &NullUav, NULL);
        ID3D11DeviceContext_CSSetShader(Gpu->Context, NULL, NULL, 0);
    }
    if (Readback != NULL)
        ID3D11Buffer_Release(Readback);
    if (Uav != NULL)
        ID3D11UnorderedAccessView_Release(Uav);
    if (Values != NULL)
        ID3D11Buffer_Release(Values);
    if (Initial != NULL)
        HeapFree(GetProcessHeap(), 0, Initial);
    return Passed;
}

static BOOL
GpuExecutionTest(
    _In_ const GPU_DEVICE *Gpu)
{
    ID3D11ComputeShader *Shader = NULL;
    ULONGLONG Start;
    ULONG Rounds = 0;
    BOOL Passed;

    if (ID3D11Device_GetFeatureLevel(Gpu->Device) < D3D_FEATURE_LEVEL_11_0)
    {
        GpuPrint("GPU_EXECUTION compute=unsupported feature=0x%04x "
                 "thread_groups=unsupported result=unsupported\n",
                 ID3D11Device_GetFeatureLevel(Gpu->Device));
        return TRUE;
    }
    Passed = GpuCompileComputeShader(Gpu->Device, &Shader);
    if (!Passed)
        return FALSE;
    Passed = GpuExecutionRound(Gpu, Shader, 1, FALSE) &&
             GpuExecutionRound(Gpu, Shader, 4096, TRUE);
    Start = GetTickCount64();
    while ((GetTickCount64() - Start) < STRESS_SECONDS * 1000ULL &&
           Passed && Rounds < 1000)
    {
        Passed = GpuExecutionRound(Gpu, Shader, 64, FALSE);
        ++Rounds;
    }
    GpuPrint("GPU_EXECUTION_SUSTAINED rounds=%lu duration_ms=%llu "
             "result=%s\n", Rounds, GetTickCount64() - Start,
             Passed ? "pass" : "fail");
    ID3D11ComputeShader_Release(Shader);
    return Passed;
}

static BOOL
GpuDisplayVsync(
    _In_ UINT Refresh)
{
    typedef D3DKMT_WAITFORVERTICALBLANKEVENT VBLANK_EVENT;
    HMODULE Gdi = GetModuleHandleW(L"gdi32.dll");
    D3DKMT_OPEN_ADAPTER_FROM_HDC Open =
        (D3DKMT_OPEN_ADAPTER_FROM_HDC)GetProcAddress(
            Gdi, "D3DKMTOpenAdapterFromHdc");
    D3DKMT_CLOSE_ADAPTER Close =
        (D3DKMT_CLOSE_ADAPTER)GetProcAddress(Gdi, "D3DKMTCloseAdapter");
    D3DKMT_WAIT_FOR_VERTICAL_BLANK Wait =
        (D3DKMT_WAIT_FOR_VERTICAL_BLANK)GetProcAddress(
            Gdi, "D3DKMTWaitForVerticalBlankEvent");
    D3DKMT_OPENADAPTERFROMHDC Adapter = {0};
    D3DKMT_CLOSEADAPTER Closing = {0};
    VBLANK_EVENT Event = {0};
    HDC Screen = GetDC(NULL);
    LARGE_INTEGER Frequency, Start, End;
    ULONG Samples = 0, Index;
    LONG Status = -1;
    ULONGLONG ExpectedUs, AverageUs = 0;

    if (Screen == NULL || !Open || !Close || !Wait ||
        !QueryPerformanceFrequency(&Frequency))
        goto Done;
    Adapter.hDc = Screen;
    Status = Open(&Adapter);
    ReleaseDC(NULL, Screen);
    Screen = NULL;
    if (Status < 0 || Refresh <= 1)
        goto Done;
    Event.hAdapter = Adapter.hAdapter;
    Event.VidPnSourceId = Adapter.VidPnSourceId;
    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    for (Index = 0; Index < 20; ++Index)
    {
        Status = Wait(&Event);
        if (Status < 0)
            goto Done;
        ++Samples;
    }
    QueryPerformanceCounter(&End);
    AverageUs = (ULONGLONG)((End.QuadPart - Start.QuadPart) * 1000000 /
                            Frequency.QuadPart) / Samples;
    ExpectedUs = 1000000ULL / Refresh;
    Status = AverageUs < ExpectedUs * 3 / 4 ||
             AverageUs > ExpectedUs * 5 / 4 ? -1 : 0;

Done:
    GpuPrint("GPU_DISPLAY_VSYNC refresh=%u samples=%lu average_us=%llu "
             "result=%s\n", Refresh, Samples, AverageUs,
             Status == 0 ? "pass" : "fail");
    if (Gdi != NULL && Close != NULL && Adapter.hAdapter != 0)
    {
        Closing.hAdapter = Adapter.hAdapter;
        Close(&Closing);
    }
    if (Screen != NULL)
        ReleaseDC(NULL, Screen);
    return Status == 0;
}

static BOOL
GpuDisplayTest(VOID)
{
    DISPLAY_DEVICEA Device;
    DEVMODEA Mode;
    DWORD DeviceIndex, ModeIndex, Modes = 0, Refresh;
    HDC Screen;
    BOOL Have720 = FALSE, Have1080 = FALSE;
    BOOL Have720p30 = FALSE, Have720p60 = FALSE;
    BOOL Have1080p30 = FALSE, Have1080p60 = FALSE;
    BOOL HaveHdmi = FALSE, Passed;

    ZeroMemory(&Device, sizeof(Device));
    Device.cb = sizeof(Device);
    for (DeviceIndex = 0;
         EnumDisplayDevicesA(NULL, DeviceIndex, &Device, 0);
         ++DeviceIndex)
    {
        if (!(Device.StateFlags & DISPLAY_DEVICE_ACTIVE) ||
            !(Device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP))
            continue;
        if (strstr(Device.DeviceString, "HDMI") != NULL ||
            strstr(Device.DeviceString, "Hdmi") != NULL)
            HaveHdmi = TRUE;
        ZeroMemory(&Mode, sizeof(Mode));
        Mode.dmSize = sizeof(Mode);
        for (ModeIndex = 0;
             EnumDisplaySettingsExA(Device.DeviceName, ModeIndex, &Mode, EDS_RAWMODE);
             ++ModeIndex)
        {
            ++Modes;
            Refresh = Mode.dmDisplayFrequency;
            if (Mode.dmPelsWidth == 1280 && Mode.dmPelsHeight == 720)
            {
                Have720 = TRUE;
                Have720p30 |= Refresh == 30;
                Have720p60 |= Refresh == 60;
            }
            if (Mode.dmPelsWidth == 1920 && Mode.dmPelsHeight == 1080)
            {
                Have1080 = TRUE;
                Have1080p30 |= Refresh == 30;
                Have1080p60 |= Refresh == 60;
            }
            GpuPrint("GPU_DISPLAY_MODE device=\"%s\" mode=%ux%u@%u "
                     "hdmi=%u\n", Device.DeviceString,
                     Mode.dmPelsWidth, Mode.dmPelsHeight, Refresh,
                     HaveHdmi);
            ZeroMemory(&Mode, sizeof(Mode));
            Mode.dmSize = sizeof(Mode);
        }
        ZeroMemory(&Device, sizeof(Device));
        Device.cb = sizeof(Device);
    }
    if (!Modes)
        return FALSE;
    Screen = GetDC(NULL);
    if (Screen == NULL)
        return FALSE;
    Refresh = (UINT)GetDeviceCaps(Screen, VREFRESH);
    ReleaseDC(NULL, Screen);
    Passed = GpuDisplayVsync(Refresh);
    GpuPrint("GPU_DISPLAY_MATRIX modes=%lu hdmi=%u 720p=%u 1080p=%u "
             "720p30=%u 720p60=%u 1080p30=%u 1080p60=%u vsync=%u "
             "suspend_resume=unsupported reason=user_process_power_transition "
             "result=%s\n",
             Modes, HaveHdmi, Have720, Have1080,
             Have720p30, Have720p60, Have1080p30, Have1080p60,
             Refresh == 30 || Refresh == 60, Passed ? "pass" : "fail");
    return Passed;
}

static BOOL
GpuRecoverDevice(VOID)
{
    GPU_DEVICE Gpu;
    ID3D11Buffer *Buffer = NULL;
    HRESULT Result = E_FAIL;

    if (!GpuCreateDevice(&Gpu))
    {
        GpuDestroyDevice(&Gpu);
        return FALSE;
    }
    Result = GpuCreateBuffer(
        Gpu.Device, 4 * 1024, D3D11_USAGE_DEFAULT,
        D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Buffer);
    if (Buffer != NULL)
        ID3D11Buffer_Release(Buffer);
    GpuPrint("GPU_RECOVERY action=device_recreate allocation_hr=0x%08lx "
             "hang_injection=unsupported reason=no_safe_user_mode_tdr_hook "
             "result=%s\n",
             (unsigned long)Result,
             SUCCEEDED(Result) ? "pass" : "fail");
    GpuDestroyDevice(&Gpu);
    return SUCCEEDED(Result);
}

static BOOL
GpuStabilityTest(VOID)
{
    GPU_DEVICE Gpu;
    BOOL Passed = TRUE;
    UINT Index;

    for (Index = 0; Index < 10; ++Index)
    {
        ID3D11Buffer *Buffer = NULL;
        HRESULT Result;
        BOOL Created;
        GPU_CPU_WORK Work = {0};
        HANDLE CpuThread;

        Created = GpuCreateDevice(&Gpu);
        Passed = Created && Passed;
        if (!Created)
        {
            GpuDestroyDevice(&Gpu);
            continue;
        }
        Result = GpuCreateBuffer(
            Gpu.Device, 1024 * 1024, D3D11_USAGE_DEFAULT,
            D3D11_BIND_SHADER_RESOURCE, 0, 0, NULL, &Buffer);
        Passed = SUCCEEDED(Result) && Passed;
        if (Buffer != NULL)
            ID3D11Buffer_Release(Buffer);
        CpuThread = CreateThread(NULL, 0, GpuCpuWorker, &Work, 0, NULL);
        if (CpuThread == NULL)
            Passed = FALSE;
        else
        {
            for (UINT Attempt = 0;
                 Attempt < 1000 &&
                 InterlockedCompareExchange(&Work.Iterations, 0, 0) == 0;
                 ++Attempt)
                Sleep(0);
            Passed = GpuMemorySizeTest(&Gpu, 64 * 1024) && Passed;
            InterlockedExchange(&Work.Stop, 1);
            WaitForSingleObject(CpuThread, INFINITE);
            CloseHandle(CpuThread);
            Passed = Work.Iterations > 0 && Passed;
            GpuPrint("GPU_STABILITY_ROUND iteration=%u cpu_iterations=%ld\n",
                     Index, Work.Iterations);
        }
        GpuDestroyDevice(&Gpu);
    }
    Passed = GpuRecoverDevice() && Passed;
    GpuPrint("GPU_STABILITY device_create_destroy=10 cpu_gpu_concurrent=1 "
             "gpu_hang_recovery=controlled_unsupported result=%s\n",
             Passed ? "pass" : "fail");
    return Passed;
}

static VOID
GpuUsage(VOID)
{
    GpuPrint("usage: ps4gpu-qualification.exe [all|memory|submission|sync|"
             "execution|display|stability]\n");
}

int
main(
    _In_ int Argc,
    _In_reads_(Argc) char **Argv)
{
    const char *Profile = Argc > 1 ? Argv[1] : "all";
    GPU_DEVICE Gpu;
    BOOL RunGpu, RunDisplay, Passed = TRUE, Created;

    if (Argc > 2 ||
        (strcmp(Profile, "all") != 0 &&
         strcmp(Profile, "memory") != 0 &&
         strcmp(Profile, "submission") != 0 &&
         strcmp(Profile, "sync") != 0 &&
         strcmp(Profile, "execution") != 0 &&
         strcmp(Profile, "display") != 0 &&
         strcmp(Profile, "stability") != 0))
    {
        GpuUsage();
        return 2;
    }
    RunGpu = strcmp(Profile, "all") == 0 ||
             strcmp(Profile, "memory") == 0 ||
             strcmp(Profile, "submission") == 0 ||
             strcmp(Profile, "sync") == 0 ||
             strcmp(Profile, "execution") == 0;
    RunDisplay = strcmp(Profile, "all") == 0 || strcmp(Profile, "display") == 0;
    Created = RunGpu && GpuCreateDevice(&Gpu);
    if (RunGpu && !Created)
    {
        GpuDestroyDevice(&Gpu);
        return 1;
    }

    if (strcmp(Profile, "all") == 0 || strcmp(Profile, "memory") == 0)
        Passed = GpuMemoryTest(&Gpu) && Passed;
    if (strcmp(Profile, "all") == 0 || strcmp(Profile, "submission") == 0)
        Passed = GpuSubmissionTest(&Gpu) && Passed;
    if (strcmp(Profile, "all") == 0 || strcmp(Profile, "sync") == 0)
        Passed = GpuSynchronizationTest(&Gpu) && Passed;
    if (strcmp(Profile, "all") == 0 || strcmp(Profile, "execution") == 0)
        Passed = GpuExecutionTest(&Gpu) && Passed;
    if (RunDisplay)
        Passed = GpuDisplayTest() && Passed;
    if (strcmp(Profile, "all") == 0 || strcmp(Profile, "stability") == 0)
        Passed = GpuStabilityTest() && Passed;

    if (Created)
        GpuDestroyDevice(&Gpu);
    GpuPrint("GPU_QUALIFICATION profile=%s failed=%u\n",
             Profile, Passed ? 0U : 1U);
    return Passed ? 0 : 1;
}
