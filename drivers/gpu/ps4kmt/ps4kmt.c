/*
 * PROJECT:     LiberNT Sony PS4 GPU user-mode support
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     User-mode D3DKMT transport library for ps4gpu.sys (ABI v2).
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS

#ifndef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION 0x11007
#endif

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <d3dkmthk.h>
#include <libernt/drivers/directx/softgpu_2d_shared.h>
#include <libernt/drivers/directx/ps4_wddm_3d.h>
#include <ps4/ps4gpu_model.h>
#include <ps4/ps4gpu_uapi.h>
#include <ps4/ps4kmt.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((LONG)(Status)) >= 0)
#endif

#define PS4KMT_SHARED_SURFACE_CACHE_SIZE 8u

typedef LONG (APIENTRY *PFN_D3DKMT_OPEN_ADAPTER_FROM_GDI_DISPLAY_NAME)(
    _Inout_ D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME *OpenAdapter);
typedef LONG (APIENTRY *PFN_D3DKMT_OPEN_ADAPTER_FROM_HDC)(
    _Inout_ D3DKMT_OPENADAPTERFROMHDC *OpenAdapter);
typedef LONG (APIENTRY *PFN_D3DKMT_CREATE_DEVICE)(
    _Inout_ D3DKMT_CREATEDEVICE *CreateDevice);
typedef LONG (APIENTRY *PFN_D3DKMT_DESTROY_DEVICE)(
    _In_ CONST D3DKMT_DESTROYDEVICE *DestroyDevice);
typedef LONG (APIENTRY *PFN_D3DKMT_CLOSE_ADAPTER)(
    _In_ CONST D3DKMT_CLOSEADAPTER *CloseAdapter);
typedef LONG (APIENTRY *PFN_D3DKMT_ESCAPE)(
    _In_ CONST D3DKMT_ESCAPE *Escape);
typedef LONG (APIENTRY *PFN_D3DKMT_CREATE_CONTEXT)(
    _Inout_ D3DKMT_CREATECONTEXT *CreateContext);
typedef LONG (APIENTRY *PFN_D3DKMT_DESTROY_CONTEXT)(
    _In_ CONST D3DKMT_DESTROYCONTEXT *DestroyContext);
typedef LONG (APIENTRY *PFN_D3DKMT_RENDER)(
    _Inout_ D3DKMT_RENDER *Render);
typedef LONG (APIENTRY *PFN_D3DKMT_QUERY_RESOURCE_INFO)(
    _Inout_ D3DKMT_QUERYRESOURCEINFO *QueryResourceInfo);
typedef LONG (APIENTRY *PFN_D3DKMT_OPEN_RESOURCE)(
    _Inout_ D3DKMT_OPENRESOURCE *OpenResource);
typedef LONG (APIENTRY *PFN_D3DKMT_DESTROY_ALLOCATION)(
    _In_ CONST D3DKMT_DESTROYALLOCATION *DestroyAllocation);
typedef LONG (APIENTRY *PFN_D3DKMT_WAIT_FOR_IDLE)(
    _In_ CONST D3DKMT_WAITFORIDLE *WaitForIdle);
typedef HDC (WINAPI *PFN_CREATE_DC_W)(
    _In_opt_ LPCWSTR Driver,
    _In_opt_ LPCWSTR Device,
    _In_opt_ LPCWSTR Output,
    _In_opt_ const DEVMODEW *InitData);
typedef BOOL (WINAPI *PFN_DELETE_DC)(
    _In_ HDC Hdc);
typedef HDC (WINAPI *PFN_GET_DC)(
    _In_opt_ HWND hWnd);
typedef INT (WINAPI *PFN_RELEASE_DC)(
    _In_opt_ HWND hWnd,
    _In_ HDC hDC);

typedef struct _PS4KMT_SHARED_SURFACE_ENTRY
{
    HANDLE SharedSurface;
    D3DKMT_HANDLE hResource;
    D3DKMT_HANDLE hAllocation;
    ULONG Width;
    ULONG Height;
    ULONG PitchBytes;
    ULONGLONG LastUsedSeq;
} PS4KMT_SHARED_SURFACE_ENTRY, *PPS4KMT_SHARED_SURFACE_ENTRY;

struct _PS4KMT_DEVICE
{
    HMODULE Gdi32Module;
    PFN_D3DKMT_OPEN_ADAPTER_FROM_GDI_DISPLAY_NAME OpenAdapterFromGdiDisplayName;
    PFN_D3DKMT_OPEN_ADAPTER_FROM_HDC OpenAdapterFromHdc;
    PFN_D3DKMT_CREATE_DEVICE CreateDevice;
    PFN_D3DKMT_DESTROY_DEVICE DestroyDevice;
    PFN_D3DKMT_CLOSE_ADAPTER CloseAdapter;
    PFN_D3DKMT_ESCAPE Escape;
    PS4KMT_RUNTIME_ESCAPE RuntimeEscape;
    PVOID RuntimeContext;
    BOOL UvdHd;
    PFN_D3DKMT_CREATE_CONTEXT CreateContext;
    PFN_D3DKMT_DESTROY_CONTEXT DestroyContext;
    PFN_D3DKMT_RENDER Render;
    PFN_D3DKMT_QUERY_RESOURCE_INFO QueryResourceInfo;
    PFN_D3DKMT_OPEN_RESOURCE OpenResource;
    PFN_D3DKMT_DESTROY_ALLOCATION DestroyAllocation;
    PFN_D3DKMT_WAIT_FOR_IDLE WaitForIdle;
    PFN_CREATE_DC_W CreateDCW;
    PFN_DELETE_DC DeleteDC;
    D3DKMT_HANDLE AdapterHandle;
    D3DKMT_HANDLE DeviceHandle;
    LUID AdapterLuid;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    CRITICAL_SECTION RwLock;
    BOOL RwLockInit;
    PPS4GPU_ESCAPE_BO_RW_LARGE RwLargeBuf;
    ULONG RwLargeBufCapacity;
    BOOL BoRwLargeUnsupported;

    /* Lazily created WDDM Node 0 render context + shared surface LRU cache */
    D3DKMT_HANDLE RenderContext;
    PVOID RenderCmdBuf;
    UINT RenderCmdBufSize;
    D3DDDI_ALLOCATIONLIST *RenderAllocList;
    UINT RenderAllocListSize;
    D3DDDI_PATCHLOCATIONLIST *RenderPatchList;
    UINT RenderPatchListSize;
    ULONGLONG SharedSurfaceSeq;
    PS4KMT_SHARED_SURFACE_ENTRY SharedCache[PS4KMT_SHARED_SURFACE_CACHE_SIZE];

    BOOL SharedCopyPending;
};

static LONG
Ps4KmtDrainSharedCopyLocked(
    _Inout_ PPS4KMT_DEVICE Device)
{
    D3DKMT_WAITFORIDLE Idle;
    LONG Status;

    if (!Device->SharedCopyPending)
        return STATUS_SUCCESS;

    ZeroMemory(&Idle, sizeof(Idle));
    Idle.hDevice = Device->DeviceHandle;
    Status = Device->WaitForIdle(&Idle);
    if (Status == STATUS_SUCCESS)
        Device->SharedCopyPending = FALSE;
    else if (NT_SUCCESS(Status))
        Status = STATUS_IO_TIMEOUT;
    return Status;
}

static VOID
Ps4KmtInitHeader(
    _Out_ PPS4GPU_ESCAPE_HEADER Header,
    _In_ ULONG Op,
    _In_ ULONG Size)
{
    Header->Magic = PS4GPU_ESCAPE_MAGIC;
    Header->Op = Op;
    Header->Size = Size;
    Header->AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Header->Status = STATUS_UNSUCCESSFUL;
    Header->Reserved = 0;
}

static VOID
Ps4KmtCloseSharedSurfaceEntryLocked(
    _Inout_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4KMT_SHARED_SURFACE_ENTRY Entry)
{
    if (Entry->hResource != 0 &&
        Device->DeviceHandle != 0 &&
        Device->DestroyAllocation != NULL)
    {
        D3DKMT_DESTROYALLOCATION Destroy;

        ZeroMemory(&Destroy, sizeof(Destroy));
        Destroy.hDevice = Device->DeviceHandle;
        Destroy.hResource = Entry->hResource;
        Device->DestroyAllocation(&Destroy);
    }
    ZeroMemory(Entry, sizeof(*Entry));
}

static VOID
Ps4KmtCloseHandles(
    _Inout_ PPS4KMT_DEVICE Device)
{
    ULONG Index;

    (VOID)Ps4KmtDrainSharedCopyLocked(Device);

    if (Device->RenderContext != 0 && Device->DestroyContext != NULL)
    {
        D3DKMT_DESTROYCONTEXT DestroyCtx;

        ZeroMemory(&DestroyCtx, sizeof(DestroyCtx));
        DestroyCtx.hContext = Device->RenderContext;
        Device->DestroyContext(&DestroyCtx);
        Device->RenderContext = 0;
    }
    for (Index = 0; Index < PS4KMT_SHARED_SURFACE_CACHE_SIZE; ++Index)
    {
        Ps4KmtCloseSharedSurfaceEntryLocked(Device, &Device->SharedCache[Index]);
    }

    Device->RenderCmdBuf = NULL;
    Device->RenderCmdBufSize = 0;
    Device->RenderAllocList = NULL;
    Device->RenderAllocListSize = 0;
    Device->RenderPatchList = NULL;
    Device->RenderPatchListSize = 0;
    Device->SharedCopyPending = FALSE;

    if (Device->DeviceHandle != 0 && Device->DestroyDevice != NULL)
    {
        D3DKMT_DESTROYDEVICE Destroy;

        ZeroMemory(&Destroy, sizeof(Destroy));
        Destroy.hDevice = Device->DeviceHandle;
        Device->DestroyDevice(&Destroy);
        Device->DeviceHandle = 0;
    }

    if (Device->AdapterHandle != 0 && Device->CloseAdapter != NULL)
    {
        D3DKMT_CLOSEADAPTER Close;

        ZeroMemory(&Close, sizeof(Close));
        Close.hAdapter = Device->AdapterHandle;
        Device->CloseAdapter(&Close);
        Device->AdapterHandle = 0;
    }

    Device->AdapterLuid.LowPart = 0;
    Device->AdapterLuid.HighPart = 0;
    Device->VidPnSourceId = 0;
}

static LONG
Ps4KmtLoadGdiProcs(
    _Inout_ PPS4KMT_DEVICE Device)
{
    HMODULE Gdi32;

    Gdi32 = LoadLibraryW(L"gdi32.dll");
    if (Gdi32 == NULL)
        return STATUS_DLL_NOT_FOUND;

    Device->Gdi32Module = Gdi32;
    Device->OpenAdapterFromGdiDisplayName =
        (PFN_D3DKMT_OPEN_ADAPTER_FROM_GDI_DISPLAY_NAME)GetProcAddress(
            Gdi32, "D3DKMTOpenAdapterFromGdiDisplayName");
    Device->OpenAdapterFromHdc =
        (PFN_D3DKMT_OPEN_ADAPTER_FROM_HDC)GetProcAddress(
            Gdi32, "D3DKMTOpenAdapterFromHdc");
    Device->CreateDevice =
        (PFN_D3DKMT_CREATE_DEVICE)GetProcAddress(
            Gdi32, "D3DKMTCreateDevice");
    Device->DestroyDevice =
        (PFN_D3DKMT_DESTROY_DEVICE)GetProcAddress(
            Gdi32, "D3DKMTDestroyDevice");
    Device->CloseAdapter =
        (PFN_D3DKMT_CLOSE_ADAPTER)GetProcAddress(
            Gdi32, "D3DKMTCloseAdapter");
    Device->Escape =
        (PFN_D3DKMT_ESCAPE)GetProcAddress(
            Gdi32, "D3DKMTEscape");
    Device->CreateContext =
        (PFN_D3DKMT_CREATE_CONTEXT)GetProcAddress(
            Gdi32, "D3DKMTCreateContext");
    Device->DestroyContext =
        (PFN_D3DKMT_DESTROY_CONTEXT)GetProcAddress(
            Gdi32, "D3DKMTDestroyContext");
    Device->Render =
        (PFN_D3DKMT_RENDER)GetProcAddress(
            Gdi32, "D3DKMTRender");
    Device->QueryResourceInfo =
        (PFN_D3DKMT_QUERY_RESOURCE_INFO)GetProcAddress(
            Gdi32, "D3DKMTQueryResourceInfo");
    Device->OpenResource =
        (PFN_D3DKMT_OPEN_RESOURCE)GetProcAddress(
            Gdi32, "D3DKMTOpenResource");
    Device->DestroyAllocation =
        (PFN_D3DKMT_DESTROY_ALLOCATION)GetProcAddress(
            Gdi32, "D3DKMTDestroyAllocation");
    Device->WaitForIdle =
        (PFN_D3DKMT_WAIT_FOR_IDLE)GetProcAddress(
            Gdi32, "D3DKMTWaitForIdle");
    Device->CreateDCW =
        (PFN_CREATE_DC_W)GetProcAddress(
            Gdi32, "CreateDCW");
    Device->DeleteDC =
        (PFN_DELETE_DC)GetProcAddress(
            Gdi32, "DeleteDC");

    if (Device->CreateDevice == NULL ||
        Device->DestroyDevice == NULL ||
        Device->CloseAdapter == NULL ||
        Device->Escape == NULL ||
        (Device->OpenAdapterFromGdiDisplayName == NULL &&
         Device->OpenAdapterFromHdc == NULL))
    {
        return STATUS_PROCEDURE_NOT_FOUND;
    }

    return STATUS_SUCCESS;
}

static LONG
Ps4KmtBindAndVerifyAdapter(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ D3DKMT_HANDLE AdapterHandle,
    _In_ LUID AdapterLuid,
    _In_ D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId)
{
    D3DKMT_CREATEDEVICE CreateDevice;
    PS4GPU_ESCAPE_QUERY_INFO Info;
    LONG Status;

    Device->AdapterHandle = AdapterHandle;
    Device->AdapterLuid = AdapterLuid;
    Device->VidPnSourceId = VidPnSourceId;

    ZeroMemory(&CreateDevice, sizeof(CreateDevice));
    CreateDevice.hAdapter = AdapterHandle;
    Status = Device->CreateDevice(&CreateDevice);
    if (!NT_SUCCESS(Status) || CreateDevice.hDevice == 0)
    {
        Ps4KmtCloseHandles(Device);
        return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
    }

    Device->DeviceHandle = CreateDevice.hDevice;

    Status = Ps4KmtQueryInfo(Device, &Info);
    if (!NT_SUCCESS(Status) ||
        Info.Header.Magic != PS4GPU_ESCAPE_MAGIC ||
        Info.Header.AbiVersion != PS4GPU_ESCAPE_ABI_VERSION)
    {
        Ps4KmtCloseHandles(Device);
        return NT_SUCCESS(Status) ? STATUS_NOT_SUPPORTED : Status;
    }

    return STATUS_SUCCESS;
}

static LONG
Ps4KmtTryOpenHdc(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ HDC hDc)
{
    D3DKMT_OPENADAPTERFROMHDC Open;
    LONG Status;

    if (hDc == NULL || Device->OpenAdapterFromHdc == NULL)
        return STATUS_NOT_SUPPORTED;

    ZeroMemory(&Open, sizeof(Open));
    Open.hDc = hDc;
    Status = Device->OpenAdapterFromHdc(&Open);
    if (!NT_SUCCESS(Status) || Open.hAdapter == 0)
        return NT_SUCCESS(Status) ? STATUS_DEVICE_DOES_NOT_EXIST : Status;

    return Ps4KmtBindAndVerifyAdapter(Device,
                                      Open.hAdapter,
                                      Open.AdapterLuid,
                                      Open.VidPnSourceId);
}

static LONG
Ps4KmtTryOpenDisplayName(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ PCWSTR DisplayName)
{
    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME Open;
    SIZE_T Index;
    LONG Status;

    if (DisplayName == NULL || Device->OpenAdapterFromGdiDisplayName == NULL)
        return STATUS_NOT_SUPPORTED;

    ZeroMemory(&Open, sizeof(Open));
    for (Index = 0;
         Index + 1 < (sizeof(Open.DeviceName) / sizeof(Open.DeviceName[0])) &&
             DisplayName[Index] != L'\0';
         Index++)
    {
        Open.DeviceName[Index] = DisplayName[Index];
    }
    Open.DeviceName[Index] = L'\0';

    Status = Device->OpenAdapterFromGdiDisplayName(&Open);
    if (!NT_SUCCESS(Status) || Open.hAdapter == 0)
        return NT_SUCCESS(Status) ? STATUS_DEVICE_DOES_NOT_EXIST : Status;

    return Ps4KmtBindAndVerifyAdapter(Device,
                                      Open.hAdapter,
                                      Open.AdapterLuid,
                                      Open.VidPnSourceId);
}

static LONG
Ps4KmtTryOpenDefaultDisplay(
    _Inout_ PPS4KMT_DEVICE Device)
{
    static const PCWSTR DisplayNames[] =
    {
        L"\\\\.\\DISPLAY1",
        L"\\\\.\\DISPLAY2",
        L"\\\\.\\DISPLAY3",
        L"\\\\.\\DISPLAY4"
    };
    ULONG Index;
    LONG LastStatus = STATUS_DEVICE_DOES_NOT_EXIST;
    HMODULE User32;
    HDC ScreenDc;

    for (Index = 0; Index < (sizeof(DisplayNames) / sizeof(DisplayNames[0])); Index++)
    {
        LastStatus = Ps4KmtTryOpenDisplayName(Device, DisplayNames[Index]);
        if (NT_SUCCESS(LastStatus))
            return STATUS_SUCCESS;
    }

    if (Device->OpenAdapterFromHdc != NULL)
    {
        User32 = LoadLibraryW(L"user32.dll");
        if (User32 != NULL)
        {
            PFN_GET_DC GetDcFn =
                (PFN_GET_DC)GetProcAddress(User32, "GetDC");
            PFN_RELEASE_DC ReleaseDcFn =
                (PFN_RELEASE_DC)GetProcAddress(User32, "ReleaseDC");

            if (GetDcFn != NULL && ReleaseDcFn != NULL)
            {
                ScreenDc = GetDcFn(NULL);
                if (ScreenDc != NULL)
                {
                    LastStatus = Ps4KmtTryOpenHdc(Device, ScreenDc);
                    ReleaseDcFn(NULL, ScreenDc);
                    if (NT_SUCCESS(LastStatus))
                    {
                        FreeLibrary(User32);
                        return STATUS_SUCCESS;
                    }
                }
            }
            FreeLibrary(User32);
        }

        if (Device->CreateDCW != NULL && Device->DeleteDC != NULL)
        {
            ScreenDc = Device->CreateDCW(L"DISPLAY", NULL, NULL, NULL);
            if (ScreenDc != NULL)
            {
                LastStatus = Ps4KmtTryOpenHdc(Device, ScreenDc);
                Device->DeleteDC(ScreenDc);
                if (NT_SUCCESS(LastStatus))
                    return STATUS_SUCCESS;
            }
        }
    }

    return LastStatus;
}

LONG
Ps4KmtOpen(
    _Out_ PPS4KMT_DEVICE *OutDevice)
{
    PPS4KMT_DEVICE Device;
    LONG Status;

    if (OutDevice == NULL)
        return STATUS_INVALID_PARAMETER;
    *OutDevice = NULL;

    Device = (PPS4KMT_DEVICE)HeapAlloc(GetProcessHeap(),
                                       HEAP_ZERO_MEMORY,
                                       sizeof(*Device));
    if (Device == NULL)
        return STATUS_NO_MEMORY;

    InitializeCriticalSection(&Device->RwLock);
    Device->RwLockInit = TRUE;

    Status = Ps4KmtLoadGdiProcs(Device);
    if (!NT_SUCCESS(Status))
    {
        Ps4KmtClose(Device);
        return Status;
    }

    Status = Ps4KmtTryOpenDefaultDisplay(Device);
    if (!NT_SUCCESS(Status))
    {
        Ps4KmtClose(Device);
        return Status;
    }

    *OutDevice = Device;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtOpenFromHdc(
    _In_ HDC hDc,
    _Out_ PPS4KMT_DEVICE *OutDevice)
{
    PPS4KMT_DEVICE Device;
    LONG Status;

    if (OutDevice == NULL)
        return STATUS_INVALID_PARAMETER;
    *OutDevice = NULL;
    if (hDc == NULL)
        return STATUS_INVALID_PARAMETER;

    Device = (PPS4KMT_DEVICE)HeapAlloc(GetProcessHeap(),
                                       HEAP_ZERO_MEMORY,
                                       sizeof(*Device));
    if (Device == NULL)
        return STATUS_NO_MEMORY;

    InitializeCriticalSection(&Device->RwLock);
    Device->RwLockInit = TRUE;

    Status = Ps4KmtLoadGdiProcs(Device);
    if (!NT_SUCCESS(Status))
    {
        Ps4KmtClose(Device);
        return Status;
    }

    Status = Ps4KmtTryOpenHdc(Device, hDc);
    if (!NT_SUCCESS(Status))
        Status = Ps4KmtTryOpenDefaultDisplay(Device);

    if (!NT_SUCCESS(Status))
    {
        Ps4KmtClose(Device);
        return Status;
    }

    *OutDevice = Device;
    return STATUS_SUCCESS;
}

VOID
Ps4KmtClose(
    _In_opt_ PPS4KMT_DEVICE Device)
{
    if (Device == NULL)
        return;

    Ps4KmtCloseHandles(Device);
    if (Device->RwLargeBuf != NULL)
    {
        HeapFree(GetProcessHeap(), 0, Device->RwLargeBuf);
        Device->RwLargeBuf = NULL;
        Device->RwLargeBufCapacity = 0;
    }
    if (Device->RwLockInit)
    {
        DeleteCriticalSection(&Device->RwLock);
        Device->RwLockInit = FALSE;
    }
    if (Device->Gdi32Module != NULL)
    {
        FreeLibrary(Device->Gdi32Module);
        Device->Gdi32Module = NULL;
    }

    HeapFree(GetProcessHeap(), 0, Device);
}

LONG
Ps4KmtOpenUvdRuntime(PS4KMT_RUNTIME_ESCAPE Escape, PVOID Context, PPS4KMT_DEVICE *OutDevice)
{
    PS4GPU_ESCAPE_QUERY_INFO Info;

    if (!OutDevice)
        return STATUS_INVALID_PARAMETER;
    *OutDevice = NULL;
    if (!Escape || !Context)
        return STATUS_INVALID_PARAMETER;

    PPS4KMT_DEVICE Device = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Device));
    if (!Device)
        return STATUS_NO_MEMORY;
    InitializeCriticalSection(&Device->RwLock);
    Device->RwLockInit = TRUE;
    Device->RuntimeEscape = Escape;
    Device->RuntimeContext = Context;
    LONG Status = Ps4KmtQueryInfo(Device, &Info);
    if (Status == STATUS_SUCCESS &&
        (Info.Header.Magic != PS4GPU_ESCAPE_MAGIC || Info.Header.AbiVersion != PS4GPU_ESCAPE_ABI_VERSION ||
         Info.PciVendorId != PS4GPU_PCI_VENDOR_AMD ||
         !(Info.Caps & PS4GPU_CAP_UVD_H264)))
        Status = STATUS_NOT_SUPPORTED;
    if (Status != STATUS_SUCCESS)
    {
        Ps4KmtClose(Device);
        return Status;
    }
    Device->UvdHd = (Info.Header.Reserved & PS4GPU_INFO_UVD_H264_HD) != 0;
    *OutDevice = Device;
    return STATUS_SUCCESS;
}

BOOL
Ps4KmtUvdSupportsHd(const PS4KMT_DEVICE *Device)
{
    return Device->UvdHd;
}

LONG
Ps4KmtEscape(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_updates_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    D3DKMT_ESCAPE Escape;
    PPS4GPU_ESCAPE_HEADER Header;
    BOOL ProtectBo = FALSE;
    LONG Status;

    if (Device == NULL || Buffer == NULL ||
        Size < sizeof(PS4GPU_ESCAPE_HEADER) ||
        (!Device->RuntimeEscape && (!Device->AdapterHandle || !Device->DeviceHandle || !Device->Escape)))
    {
        return STATUS_INVALID_PARAMETER;
    }

    Header = (PPS4GPU_ESCAPE_HEADER)Buffer;

    /* A pending WDDM present still reads the source BO. Serialize it with
     * escapes that can access or release BOs. */
    switch (Header->Op)
    {
        case PS4GPU_ESCAPE_OP_BO_DESTROY:
        case PS4GPU_ESCAPE_OP_BO_RW:
        case PS4GPU_ESCAPE_OP_BO_RW_LARGE:
        case PS4GPU_ESCAPE_OP_BO_MAP:
        case PS4GPU_ESCAPE_OP_BO_UNMAP:
        case PS4GPU_ESCAPE_OP_CS_SUBMIT:
        case PS4GPU_ESCAPE_OP_BLT_2D:
        case PS4GPU_ESCAPE_OP_GFX3D_CLEAR:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX2:
        case PS4GPU_ESCAPE_OP_GFX3D_PROG_DRAW:
        case PS4GPU_ESCAPE_OP_GFX3D_PROG_MRT:
        case PS4GPU_ESCAPE_OP_GFX3D_COMPUTE:
        case PS4GPU_ESCAPE_OP_PRESENT_BO:
        case PS4GPU_ESCAPE_OP_UVD_H264_FRAME:
        case PS4GPU_ESCAPE_OP_VCE_H264_FRAME:
            EnterCriticalSection(&Device->RwLock);
            Status = Ps4KmtDrainSharedCopyLocked(Device);
            if (!NT_SUCCESS(Status))
            {
                LeaveCriticalSection(&Device->RwLock);
                return Status;
            }
            ProtectBo = TRUE;
            break;

        default:
            break;
    }

    ZeroMemory(&Escape, sizeof(Escape));
    Escape.hAdapter = Device->AdapterHandle;
    Escape.hDevice = Device->DeviceHandle;
    Escape.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Escape.Flags.Value = 0;
    /* WAIT_FENCE observes an existing fence; it doesn't submit GPU work or
     * need second-level synchronization. Normal adapter synchronization stays enabled. */
    switch (Header->Op)
    {
        case PS4GPU_ESCAPE_OP_CS_SUBMIT:
        case PS4GPU_ESCAPE_OP_BLT_2D:
        case PS4GPU_ESCAPE_OP_GFX3D_CLEAR:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX:
        case PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX2:
        case PS4GPU_ESCAPE_OP_GFX3D_PROG_DRAW:
        case PS4GPU_ESCAPE_OP_GFX3D_PROG_MRT:
        case PS4GPU_ESCAPE_OP_GFX3D_COMPUTE:
        case PS4GPU_ESCAPE_OP_GFX3D_TEST:
        case PS4GPU_ESCAPE_OP_RUN_SELFTEST:
        case PS4GPU_ESCAPE_OP_PRESENT_BO:
        case PS4GPU_ESCAPE_OP_UVD_H264_FRAME:
        case PS4GPU_ESCAPE_OP_VCE_H264_FRAME:
            Escape.Flags.HardwareAccess = 1;
            break;

        default:
            break;
    }
    Escape.pPrivateDriverData = Buffer;
    Escape.PrivateDriverDataSize = Size;
    Escape.hContext = 0;

    Status = Device->RuntimeEscape ?
        Device->RuntimeEscape(Device->RuntimeContext, Buffer, Size, Escape.Flags.HardwareAccess) :
        Device->Escape(&Escape);
    if (ProtectBo)
        LeaveCriticalSection(&Device->RwLock);
    if (!NT_SUCCESS(Status) || (Device->RuntimeEscape && Status != STATUS_SUCCESS))
        return Status;

    return Header->Status;
}

LONG
Ps4KmtUvdDecodeH264(PPS4KMT_DEVICE Device, const PS4_UVD_H264_FRAME_TRANSFER *Frame)
{
    PS4GPU_ESCAPE_UVD_H264_FRAME Request = {0};
    C_ASSERT(sizeof(Request) == 504);

    if (Device == NULL || Frame == NULL || !Ps4UvdValidFrameTransfer(Frame))
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_UVD_H264_FRAME, sizeof(Request));
    Request.Frame = *Frame;
    return Ps4KmtEscape(Device, &Request, sizeof(Request));
}

LONG
Ps4KmtUvdReserveH264(PPS4KMT_DEVICE Device, ULONG CodedWidth, ULONG CodedHeight,
                    ULONG MaxBitstreamBytes, PULONG Session)
{
    PS4GPU_ESCAPE_UVD_H264_SESSION Request = {0};
    C_ASSERT(sizeof(Request) == 40);
    if (!Session)
        return STATUS_INVALID_PARAMETER;
    *Session = 0;
    if (!Device || !Ps4UvdGetPackedNv12Bytes(CodedWidth, CodedHeight) ||
        ((CodedWidth | CodedHeight) & 15) || !MaxBitstreamBytes ||
        MaxBitstreamBytes > PS4_UVD_H264_MAX_TRANSFER_BYTES)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_UVD_H264_RESERVE, sizeof(Request));
    Request.CodedWidth = CodedWidth;
    Request.CodedHeight = CodedHeight;
    Request.MaxBitstreamBytes = MaxBitstreamBytes;
    const LONG Status = Ps4KmtEscape(Device, &Request, sizeof(Request));
    if (Status != STATUS_SUCCESS)
        return Status;
    if (!Request.Session)
        return STATUS_INVALID_HANDLE;
    *Session = Request.Session;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtUvdReleaseH264(PPS4KMT_DEVICE Device, ULONG Session)
{
    PS4GPU_ESCAPE_UVD_H264_SESSION Request = {0};
    if (!Device || !Session)
        return STATUS_INVALID_PARAMETER;
    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_UVD_H264_RELEASE, sizeof(Request));
    Request.Session = Session;
    return Ps4KmtEscape(Device, &Request, sizeof(Request));
}

LONG
Ps4KmtUvdDecodeH264ToMemory(
    PPS4KMT_DEVICE Device, const PS4_UVD_H264_FRAME_TRANSFER *Frame,
    const VOID *Vcl, ULONG VclBytes, VOID *Nv12, ULONG Nv12Bytes)
{
    if (!Device || !Frame || !Vcl || !Nv12 || !Ps4UvdValidFrameTransfer(Frame) ||
        VclBytes != Frame->Picture.BitstreamBytes)
        return STATUS_INVALID_PARAMETER;

    const ULONG OutputBytes = Ps4UvdGetPackedNv12Bytes(Frame->VisibleWidth, Frame->VisibleHeight);
    if (Nv12Bytes < OutputBytes)
        return STATUS_BUFFER_TOO_SMALL;

    LONG Status = Ps4KmtBoWrite(Device, Frame->BitstreamBo, 0, Vcl, VclBytes);
    if (Status != STATUS_SUCCESS)
        return Status;
    Status = Ps4KmtUvdDecodeH264(Device, Frame);
    if (Status != STATUS_SUCCESS)
        return Status;
    return Ps4KmtBoRead(Device, Frame->Nv12Bo, 0, Nv12, OutputBytes);
}

LONG
Ps4KmtUvdCloseDecoder(PS4KMT_UVD_DECODER *Decoder)
{
    LONG Status;

    if (!Decoder)
        return STATUS_INVALID_PARAMETER;
    if (!Decoder->Device)
        return STATUS_SUCCESS;
    if (Decoder->Session)
    {
        Status = Ps4KmtUvdReleaseH264(Decoder->Device, Decoder->Session);
        if (Status != STATUS_SUCCESS)
            return Status;
        Decoder->Session = 0;
    }
    if (Decoder->Nv12Bo)
    {
        Status = Ps4KmtBoDestroy(Decoder->Device, Decoder->Nv12Bo);
        if (Status != STATUS_SUCCESS)
            return Status;
        Decoder->Nv12Bo = 0;
    }
    if (Decoder->BitstreamBo)
    {
        Status = Ps4KmtBoDestroy(Decoder->Device, Decoder->BitstreamBo);
        if (Status != STATUS_SUCCESS)
            return Status;
    }
    ZeroMemory(Decoder, sizeof(*Decoder));
    return STATUS_SUCCESS;
}

LONG
Ps4KmtUvdOpenDecoder(PPS4KMT_DEVICE Device, ULONG CodedWidth, ULONG CodedHeight,
                     ULONG VisibleWidth, ULONG VisibleHeight, ULONG MaxBitstreamBytes,
                     PS4KMT_UVD_DECODER *Decoder)
{
    const ULONG Nv12Bytes = Ps4UvdGetPackedNv12Bytes(VisibleWidth, VisibleHeight);
    PS4KMT_BO Bo;
    LONG Status;

    if (!Device || !Decoder || Decoder->Device || !Nv12Bytes ||
        VisibleWidth > CodedWidth || VisibleHeight > CodedHeight)
        return STATUS_INVALID_PARAMETER;

    Status = Ps4KmtUvdReserveH264(Device, CodedWidth, CodedHeight, MaxBitstreamBytes, &Decoder->Session);
    if (Status != STATUS_SUCCESS)
        return Status;

    Decoder->Device = Device;
    Status = Ps4KmtBoCreate(Device, MaxBitstreamBytes, 0, PS4GPU_BO_DOMAIN_GTT,
                           PS4GPU_BO_FLAG_CPU_ACCESS, &Bo);
    if (Status == STATUS_SUCCESS)
    {
        Decoder->BitstreamBo = Bo.Handle;
        Status = Ps4KmtBoCreate(Device, Nv12Bytes, 0, PS4GPU_BO_DOMAIN_GTT,
                               PS4GPU_BO_FLAG_CPU_ACCESS, &Bo);
        if (Status == STATUS_SUCCESS)
        {
            Decoder->Nv12Bo = Bo.Handle;
            Decoder->CodedWidth = CodedWidth;
            Decoder->CodedHeight = CodedHeight;
            Decoder->MaxBitstreamBytes = MaxBitstreamBytes;
            Decoder->VisibleWidth = VisibleWidth;
            Decoder->VisibleHeight = VisibleHeight;
            return STATUS_SUCCESS;
        }
    }

    const LONG Cleanup = Ps4KmtUvdCloseDecoder(Decoder);
    return Cleanup == STATUS_SUCCESS ? Status : Cleanup;
}

LONG
Ps4KmtUvdDecodePicture(const PS4KMT_UVD_DECODER *Decoder, const PS4_UVD_H264_PICTURE *Picture,
                       const VOID *Vcl, ULONG VclBytes, VOID *Nv12, ULONG Nv12Bytes)
{
    if (!Decoder || !Picture)
        return STATUS_INVALID_PARAMETER;
    if (!Decoder->Device || !Decoder->Session || !Decoder->BitstreamBo || !Decoder->Nv12Bo)
        return STATUS_INVALID_DEVICE_STATE;
    if (Decoder->CodedWidth != Picture->CodedWidth || Decoder->CodedHeight != Picture->CodedHeight)
        return STATUS_INVALID_PARAMETER;
    if (Picture->BitstreamBytes > Decoder->MaxBitstreamBytes)
        return STATUS_BUFFER_TOO_SMALL;

    const PS4_UVD_H264_FRAME_TRANSFER Frame = {
        .Session = Decoder->Session, .BitstreamBo = Decoder->BitstreamBo, .Nv12Bo = Decoder->Nv12Bo,
        .VisibleWidth = Decoder->VisibleWidth, .VisibleHeight = Decoder->VisibleHeight, .Picture = *Picture
    };
    return Ps4KmtUvdDecodeH264ToMemory(Decoder->Device, &Frame, Vcl, VclBytes, Nv12, Nv12Bytes);
}

LONG
Ps4KmtVceReserveH264(PPS4KMT_DEVICE Device, const PS4_VCE_H264_CONFIG *Config, PULONG Session)
{
    PS4GPU_ESCAPE_VCE_H264_SESSION Request = {0};

    if (!Session)
        return STATUS_INVALID_PARAMETER;
    *Session = 0;
    if (!Device || !Ps4VceValidH264Config(Config))
        return STATUS_INVALID_PARAMETER;
    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_VCE_H264_RESERVE, sizeof(Request));
    Request.Config = *Config;
    const LONG Status = Ps4KmtEscape(Device, &Request, sizeof(Request));
    if (Status != STATUS_SUCCESS)
        return Status;
    if (!Request.Session)
        return STATUS_INVALID_HANDLE;
    *Session = Request.Session;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtVceReleaseH264(PPS4KMT_DEVICE Device, ULONG Session)
{
    PS4GPU_ESCAPE_VCE_H264_SESSION Request = {0};

    if (!Device || !Session)
        return STATUS_INVALID_PARAMETER;
    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_VCE_H264_RELEASE, sizeof(Request));
    Request.Session = Session;
    return Ps4KmtEscape(Device, &Request, sizeof(Request));
}

LONG
Ps4KmtVceEncodeH264(PPS4KMT_DEVICE Device, PS4_VCE_H264_FRAME_TRANSFER *Frame)
{
    PS4GPU_ESCAPE_VCE_H264_FRAME Request = {0};

    if (!Device || !Ps4VceValidFrameTransfer(Frame))
        return STATUS_INVALID_PARAMETER;
    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_VCE_H264_FRAME, sizeof(Request));
    Request.Frame = *Frame;
    const LONG Status = Ps4KmtEscape(Device, &Request, sizeof(Request));
    if (Status == STATUS_SUCCESS)
        *Frame = Request.Frame;
    return Status;
}

LONG
Ps4KmtVceControlH264(PPS4KMT_DEVICE Device, ULONG Session, ULONG Action)
{
    PS4GPU_ESCAPE_VCE_H264_CONTROL Request = {0};

    if (!Device || !Session ||
        (Action != PS4GPU_VIDEO_CONTROL_FLUSH && Action != PS4GPU_VIDEO_CONTROL_RESET))
        return STATUS_INVALID_PARAMETER;
    Ps4KmtInitHeader(&Request.Header, PS4GPU_ESCAPE_OP_VCE_H264_CONTROL, sizeof(Request));
    Request.Session = Session;
    Request.Action = Action;
    return Ps4KmtEscape(Device, &Request, sizeof(Request));
}

LONG
Ps4KmtVceCloseEncoder(PS4KMT_VCE_ENCODER *Encoder)
{
    LONG Status;

    if (!Encoder)
        return STATUS_INVALID_PARAMETER;
    if (!Encoder->Device)
        return STATUS_SUCCESS;
    if (Encoder->Session)
    {
        Status = Ps4KmtVceReleaseH264(Encoder->Device, Encoder->Session);
        if (Status != STATUS_SUCCESS)
            return Status;
        Encoder->Session = 0;
    }
    if (Encoder->BitstreamBo)
    {
        Status = Ps4KmtBoDestroy(Encoder->Device, Encoder->BitstreamBo);
        if (Status != STATUS_SUCCESS)
            return Status;
        Encoder->BitstreamBo = 0;
    }
    if (Encoder->Nv12Bo)
    {
        Status = Ps4KmtBoDestroy(Encoder->Device, Encoder->Nv12Bo);
        if (Status != STATUS_SUCCESS)
            return Status;
    }
    ZeroMemory(Encoder, sizeof(*Encoder));
    return STATUS_SUCCESS;
}

LONG
Ps4KmtVceOpenEncoder(PPS4KMT_DEVICE Device, const PS4_VCE_H264_CONFIG *Config,
                     PS4KMT_VCE_ENCODER *Encoder)
{
    PS4KMT_BO Bo;
    LONG Status;
    const ULONG Nv12Bytes = Config ? Ps4VceGetPackedNv12Bytes(Config->CodedWidth,
                                                             Config->CodedHeight) : 0;

    if (!Device || !Encoder || Encoder->Device || !Ps4VceValidH264Config(Config) || !Nv12Bytes)
        return STATUS_INVALID_PARAMETER;
    Status = Ps4KmtVceReserveH264(Device, Config, &Encoder->Session);
    if (Status != STATUS_SUCCESS)
        return Status;
    Encoder->Device = Device;
    Encoder->Config = *Config;
    Encoder->Nv12Bytes = Nv12Bytes;
    Status = Ps4KmtBoCreate(Device, Nv12Bytes, 0, PS4GPU_BO_DOMAIN_GTT,
                           PS4GPU_BO_FLAG_CPU_ACCESS, &Bo);
    if (Status == STATUS_SUCCESS)
    {
        Encoder->Nv12Bo = Bo.Handle;
        Status = Ps4KmtBoCreate(Device, Config->MaxBitstreamBytes, 0, PS4GPU_BO_DOMAIN_GTT,
                                PS4GPU_BO_FLAG_CPU_ACCESS, &Bo);
        if (Status == STATUS_SUCCESS)
        {
            Encoder->BitstreamBo = Bo.Handle;
            return STATUS_SUCCESS;
        }
    }
    const LONG Cleanup = Ps4KmtVceCloseEncoder(Encoder);
    return Cleanup == STATUS_SUCCESS ? Status : Cleanup;
}

LONG
Ps4KmtVceEncodeToMemory(PS4KMT_VCE_ENCODER *Encoder,
                        const PS4_VCE_H264_PICTURE *Picture,
                        const VOID *Nv12, ULONG Nv12Bytes,
                        VOID *Bitstream, ULONG BitstreamBytes,
                        PULONG EncodedBytes)
{
    if (!Encoder || !Picture || !Nv12 || !Bitstream || !EncodedBytes)
        return STATUS_INVALID_PARAMETER;
    *EncodedBytes = 0;
    if (!Encoder->Device || !Encoder->Session || !Encoder->Nv12Bo || !Encoder->BitstreamBo)
        return STATUS_INVALID_DEVICE_STATE;
    if (Nv12Bytes != Encoder->Nv12Bytes || BitstreamBytes < Encoder->Config.MaxBitstreamBytes)
        return STATUS_BUFFER_TOO_SMALL;
    LONG Status = Ps4KmtBoWrite(Encoder->Device, Encoder->Nv12Bo, 0, Nv12, Nv12Bytes);
    if (Status != STATUS_SUCCESS)
        return Status;
    PS4_VCE_H264_FRAME_TRANSFER Frame =
    {
        .Session = Encoder->Session,
        .Nv12Bo = Encoder->Nv12Bo,
        .BitstreamBo = Encoder->BitstreamBo,
        .Picture = *Picture
    };
    Status = Ps4KmtVceEncodeH264(Encoder->Device, &Frame);
    if (Status != STATUS_SUCCESS)
        return Status;
    if (!Frame.EncodedBytes || Frame.EncodedBytes > BitstreamBytes)
        return STATUS_IO_DEVICE_ERROR;
    Status = Ps4KmtBoRead(Encoder->Device, Encoder->BitstreamBo, 0, Bitstream, Frame.EncodedBytes);
    if (Status == STATUS_SUCCESS)
        *EncodedBytes = Frame.EncodedBytes;
    return Status;
}

LONG
Ps4KmtVceFlushEncoder(PS4KMT_VCE_ENCODER *Encoder)
{
    if (!Encoder || !Encoder->Device || !Encoder->Session)
        return STATUS_INVALID_DEVICE_STATE;
    return Ps4KmtVceControlH264(Encoder->Device, Encoder->Session, PS4GPU_VIDEO_CONTROL_FLUSH);
}

LONG
Ps4KmtVceResetEncoder(PS4KMT_VCE_ENCODER *Encoder)
{
    if (!Encoder || !Encoder->Device || !Encoder->Session)
        return STATUS_INVALID_DEVICE_STATE;
    return Ps4KmtVceControlH264(Encoder->Device, Encoder->Session, PS4GPU_VIDEO_CONTROL_RESET);
}

LONG
Ps4KmtQueryInfo(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PPS4GPU_ESCAPE_QUERY_INFO OutInfo)
{
    if (Device == NULL || OutInfo == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutInfo, sizeof(*OutInfo));
    Ps4KmtInitHeader(&OutInfo->Header,
                     PS4GPU_ESCAPE_OP_QUERY_INFO,
                     sizeof(*OutInfo));

    return Ps4KmtEscape(Device, OutInfo, sizeof(*OutInfo));
}

LONG
Ps4KmtQueryStats(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PPS4GPU_ESCAPE_QUERY_STATS OutStats)
{
    if (Device == NULL || OutStats == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutStats, sizeof(*OutStats));
    Ps4KmtInitHeader(&OutStats->Header,
                     PS4GPU_ESCAPE_OP_QUERY_STATS,
                     sizeof(*OutStats));

    return Ps4KmtEscape(Device, OutStats, sizeof(*OutStats));
}

LONG
Ps4KmtQueryVideoCaps(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PPS4GPU_ESCAPE_QUERY_VIDEO_CAPS OutCaps)
{
    if (Device == NULL || OutCaps == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutCaps, sizeof(*OutCaps));
    Ps4KmtInitHeader(&OutCaps->Header,
                     PS4GPU_ESCAPE_OP_QUERY_VIDEO_CAPS,
                     sizeof(*OutCaps));

    return Ps4KmtEscape(Device, OutCaps, sizeof(*OutCaps));
}

LONG
Ps4KmtBoCreate(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONGLONG Size,
    _In_ ULONGLONG Alignment,
    _In_ ULONG Domain,
    _In_ ULONG Flags,
    _Out_ PPS4KMT_BO OutBo)
{
    PS4GPU_ESCAPE_BO_CREATE Req;
    LONG Status;

    if (Device == NULL || OutBo == NULL || Size == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutBo, sizeof(*OutBo));
    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_BO_CREATE,
                     sizeof(Req));
    Req.Size = Size;
    Req.Alignment = Alignment;
    Req.Domain = Domain;
    Req.Flags = Flags;

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (!NT_SUCCESS(Status))
        return Status;

    OutBo->Handle = Req.BoHandle;
    OutBo->Domain = Domain;
    OutBo->Flags = Flags;
    OutBo->GpuMcAddr = Req.GpuMcAddr;
    OutBo->ActualSize = Req.ActualSize;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtBoDestroy(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle)
{
    PS4GPU_ESCAPE_BO_DESTROY Req;

    if (Device == NULL || BoHandle == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_BO_DESTROY,
                     sizeof(Req));
    Req.BoHandle = BoHandle;

    return Ps4KmtEscape(Device, &Req, sizeof(Req));
}

static PPS4GPU_ESCAPE_BO_RW_LARGE
Ps4KmtEnsureRwLargeBuf(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ ULONG NeededBytes)
{
    ULONG AllocBytes;
    PPS4GPU_ESCAPE_BO_RW_LARGE NewBuf;

    if (Device->RwLargeBuf != NULL && Device->RwLargeBufCapacity >= NeededBytes)
        return Device->RwLargeBuf;

    AllocBytes = FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW_LARGE, Data) + PS4GPU_BO_RW_LARGE_MAX_BYTES;
    if (NeededBytes > AllocBytes)
        AllocBytes = NeededBytes;

    NewBuf = (PPS4GPU_ESCAPE_BO_RW_LARGE)HeapAlloc(GetProcessHeap(), 0, AllocBytes);
    if (NewBuf == NULL)
        return NULL;

    if (Device->RwLargeBuf != NULL)
        HeapFree(GetProcessHeap(), 0, Device->RwLargeBuf);

    Device->RwLargeBuf = NewBuf;
    Device->RwLargeBufCapacity = AllocBytes;
    return NewBuf;
}

static LONG
Ps4KmtBoRwSmall(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle,
    _In_ BOOL IsWrite,
    _In_ ULONGLONG Offset,
    _Inout_updates_bytes_(Length) VOID *Data,
    _In_ ULONG Length)
{
    PS4GPU_ESCAPE_BO_RW Req;
    UCHAR *Ptr = (UCHAR *)Data;
    ULONG Remaining = Length;
    ULONGLONG CurrentOffset = Offset;
    LONG Status;

    while (Remaining != 0)
    {
        ULONG Chunk = Remaining;
        if (Chunk > sizeof(Req.Data))
            Chunk = sizeof(Req.Data);

        ZeroMemory(&Req, FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW, Data));
        Ps4KmtInitHeader(&Req.Header,
                         PS4GPU_ESCAPE_OP_BO_RW,
                         sizeof(Req));
        Req.BoHandle = BoHandle;
        Req.IsWrite = IsWrite ? 1u : 0u;
        Req.Offset = CurrentOffset;
        Req.Length = Chunk;
        if (IsWrite)
            CopyMemory(Req.Data, Ptr, Chunk);

        Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
        if (!NT_SUCCESS(Status))
            return Status;

        if (!IsWrite)
            CopyMemory(Ptr, Req.Data, Chunk);

        Ptr += Chunk;
        CurrentOffset += Chunk;
        Remaining -= Chunk;
    }

    return STATUS_SUCCESS;
}

static LONG
Ps4KmtBoRwInternal(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle,
    _In_ BOOL IsWrite,
    _In_ ULONGLONG Offset,
    _Inout_updates_bytes_(Length) VOID *Data,
    _In_ ULONG Length)
{
    UCHAR *Ptr = (UCHAR *)Data;
    ULONG Remaining = Length;
    ULONGLONG CurrentOffset = Offset;
    LONG Status;

    if (Device == NULL || BoHandle == 0 || (Length != 0 && Data == NULL))
        return STATUS_INVALID_PARAMETER;
    if (Length == 0)
        return STATUS_SUCCESS;
    if (Offset + (ULONGLONG)Length < Offset)
        return STATUS_INVALID_PARAMETER;

    if (Length <= 4096u || Device->BoRwLargeUnsupported)
        return Ps4KmtBoRwSmall(Device, BoHandle, IsWrite, Offset, Data, Length);

    while (Remaining != 0)
    {
        ULONG Chunk;
        ULONG TotalSize;
        PPS4GPU_ESCAPE_BO_RW_LARGE Req;

        if (Remaining <= 4096u)
            return Ps4KmtBoRwSmall(Device, BoHandle, IsWrite, CurrentOffset, Ptr, Remaining);

        Chunk = Remaining;
        if (Chunk > PS4GPU_BO_RW_LARGE_MAX_BYTES)
            Chunk = PS4GPU_BO_RW_LARGE_MAX_BYTES;

        TotalSize = FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW_LARGE, Data) + Chunk;

        EnterCriticalSection(&Device->RwLock);
        Req = Ps4KmtEnsureRwLargeBuf(Device, TotalSize);
        if (Req == NULL)
        {
            LeaveCriticalSection(&Device->RwLock);
            return Ps4KmtBoRwSmall(Device, BoHandle, IsWrite, CurrentOffset, Ptr, Remaining);
        }

        ZeroMemory(Req, FIELD_OFFSET(PS4GPU_ESCAPE_BO_RW_LARGE, Data));
        Ps4KmtInitHeader(&Req->Header,
                         PS4GPU_ESCAPE_OP_BO_RW_LARGE,
                         TotalSize);
        Req->BoHandle = BoHandle;
        Req->IsWrite = IsWrite ? 1u : 0u;
        Req->Offset = CurrentOffset;
        Req->Length = Chunk;
        if (IsWrite)
            CopyMemory(Req->Data, Ptr, Chunk);

        Status = Ps4KmtEscape(Device, Req, TotalSize);
        if (NT_SUCCESS(Status) && !IsWrite)
            CopyMemory(Ptr, Req->Data, Chunk);
        LeaveCriticalSection(&Device->RwLock);

        if (!NT_SUCCESS(Status))
        {
            if (Status == STATUS_INVALID_PARAMETER ||
                Status == STATUS_NOT_SUPPORTED ||
                Status == STATUS_NOT_IMPLEMENTED ||
                Status == STATUS_INVALID_DEVICE_REQUEST ||
                Status == STATUS_BUFFER_TOO_SMALL)
            {
                Status = Ps4KmtBoRwSmall(Device, BoHandle, IsWrite, CurrentOffset, Ptr, Remaining);
                if (NT_SUCCESS(Status))
                    Device->BoRwLargeUnsupported = TRUE;
                return Status;
            }
            return Status;
        }

        Ptr += Chunk;
        CurrentOffset += Chunk;
        Remaining -= Chunk;
    }

    return STATUS_SUCCESS;
}

LONG
Ps4KmtBoWrite(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG Offset,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    return Ps4KmtBoRwInternal(Device,
                              BoHandle,
                              TRUE,
                              Offset,
                              (VOID *)(ULONG_PTR)Data,
                              Length);
}

LONG
Ps4KmtBoRead(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG Offset,
    _Out_writes_bytes_(Length) VOID *Data,
    _In_ ULONG Length)
{
    return Ps4KmtBoRwInternal(Device,
                              BoHandle,
                              FALSE,
                              Offset,
                              Data,
                              Length);
}

LONG
Ps4KmtBoMap(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle,
    _Out_ PVOID *OutUserVa,
    _Out_opt_ PULONGLONG OutMappedSize)
{
    PS4GPU_ESCAPE_BO_MAP Req;
    LONG Status;

    if (OutUserVa != NULL)
        *OutUserVa = NULL;
    if (OutMappedSize != NULL)
        *OutMappedSize = 0;

    if (Device == NULL || BoHandle == 0 || OutUserVa == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_BO_MAP,
                     sizeof(Req));
    Req.BoHandle = BoHandle;
    Req.Flags = 0;

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (!NT_SUCCESS(Status))
        return Status;
    if (Req.UserVa == 0)
        return STATUS_UNSUCCESSFUL;

    *OutUserVa = (PVOID)(ULONG_PTR)Req.UserVa;
    if (OutMappedSize != NULL)
        *OutMappedSize = Req.MappedSize;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtBoUnmap(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ ULONG BoHandle)
{
    PS4GPU_ESCAPE_BO_UNMAP Req;

    if (Device == NULL || BoHandle == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_BO_UNMAP,
                     sizeof(Req));
    Req.BoHandle = BoHandle;

    return Ps4KmtEscape(Device, &Req, sizeof(Req));
}

LONG
Ps4KmtVmCreate(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PULONG OutVmId)
{
    PS4GPU_ESCAPE_VM_CREATE Req;
    LONG Status;

    if (Device == NULL || OutVmId == NULL)
        return STATUS_INVALID_PARAMETER;

    *OutVmId = 0;
    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_VM_CREATE,
                     sizeof(Req));

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (!NT_SUCCESS(Status))
        return Status;

    *OutVmId = Req.VmId;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtVmDestroy(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG VmId)
{
    PS4GPU_ESCAPE_VM_DESTROY Req;

    if (Device == NULL || VmId == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_VM_DESTROY,
                     sizeof(Req));
    Req.VmId = VmId;

    return Ps4KmtEscape(Device, &Req, sizeof(Req));
}

LONG
Ps4KmtVmMap(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG VmId,
    _In_ ULONG BoHandle,
    _In_ ULONGLONG GpuVa,
    _In_ ULONGLONG BoOffset,
    _In_ ULONGLONG Size,
    _In_ ULONG Flags)
{
    PS4GPU_ESCAPE_VM_MAP Req;

    if (Device == NULL || VmId == 0 || Size == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_VM_MAP,
                     sizeof(Req));
    Req.VmId = VmId;
    Req.BoHandle = BoHandle;
    Req.GpuVa = GpuVa;
    Req.BoOffset = BoOffset;
    Req.Size = Size;
    Req.Flags = Flags;

    return Ps4KmtEscape(Device, &Req, sizeof(Req));
}

LONG
Ps4KmtCsSubmit(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG Ring,
    _In_ ULONG VmId,
    _In_ ULONGLONG IbGpuAddr,
    _In_ ULONG IbDwords,
    _In_ ULONG Flags,
    _Out_opt_ PULONGLONG OutFence)
{
    PS4GPU_ESCAPE_CS_SUBMIT Req;
    LONG Status;

    if (OutFence != NULL)
        *OutFence = 0;
    if (Device == NULL || IbGpuAddr == 0 || IbDwords == 0)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_CS_SUBMIT,
                     sizeof(Req));
    Req.Ring = Ring;
    Req.VmId = VmId;
    Req.IbGpuAddr = IbGpuAddr;
    Req.IbDwords = IbDwords;
    Req.Flags = Flags;

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (!NT_SUCCESS(Status))
        return Status;

    if (OutFence != NULL)
        *OutFence = Req.Fence;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtWaitFence(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG Ring,
    _In_ ULONGLONG Fence,
    _In_ ULONG TimeoutMs,
    _Out_opt_ PULONGLONG OutCompletedFence)
{
    PS4GPU_ESCAPE_WAIT_FENCE Req;
    LONG Status;

    if (OutCompletedFence != NULL)
        *OutCompletedFence = 0;
    if (Device == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_WAIT_FENCE,
                     sizeof(Req));
    Req.Ring = Ring;
    Req.TimeoutMs = TimeoutMs;
    Req.Fence = Fence;

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (OutCompletedFence != NULL)
        *OutCompletedFence = Req.CompletedFence;
    return Status;
}

LONG
Ps4KmtRunSelftest(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PPS4GPU_ESCAPE_RUN_SELFTEST OutResult)
{
    if (Device == NULL || OutResult == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutResult, sizeof(*OutResult));
    Ps4KmtInitHeader(&OutResult->Header,
                     PS4GPU_ESCAPE_OP_RUN_SELFTEST,
                     sizeof(*OutResult));

    return Ps4KmtEscape(Device, OutResult, sizeof(*OutResult));
}

LONG
Ps4KmtBlt2d(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_BLT_2D Blt)
{
    if (Device == NULL || Blt == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Blt->Header,
                     PS4GPU_ESCAPE_OP_BLT_2D,
                     sizeof(*Blt));

    return Ps4KmtEscape(Device, Blt, sizeof(*Blt));
}

LONG
Ps4KmtGfx3dClear(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_CLEAR Clear)
{
    if (Device == NULL || Clear == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Clear->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_CLEAR,
                     sizeof(*Clear));

    return Ps4KmtEscape(Device, Clear, sizeof(*Clear));
}

LONG
Ps4KmtGfx3dDraw(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW Draw)
{
    if (Device == NULL || Draw == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Draw->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_DRAW,
                     sizeof(*Draw));

    return Ps4KmtEscape(Device, Draw, sizeof(*Draw));
}

LONG
Ps4KmtGfx3dDrawBo(
    _In_ PPS4KMT_DEVICE Device,
    _In_ ULONG TargetBoHandle,
    _In_ ULONG TargetWidth,
    _In_ ULONG TargetHeight,
    _In_ ULONG TargetPitchPixels,
    _In_ ULONG TextureBoHandle,
    _In_ ULONG TextureWidth,
    _In_ ULONG TextureHeight,
    _In_ ULONG TexturePitchPixels,
    _In_ ULONG VertexBoHandle,
    _In_ ULONGLONG VertexBoOffset,
    _In_ ULONG VertexCount,
    _In_ ULONG ClearColorArgb,
    _In_ ULONG Flags,
    _Out_opt_ PULONGLONG OutFence,
    _Out_opt_ PULONG OutDurationUs)
{
    PS4GPU_ESCAPE_GFX3D_DRAW_BO Req;
    LONG Status;

    if (OutFence != NULL)
        *OutFence = 0;
    if (OutDurationUs != NULL)
        *OutDurationUs = 0;

    if (Device == NULL ||
        TargetBoHandle == 0 ||
        TargetWidth == 0 ||
        TargetHeight == 0 ||
        VertexBoHandle == 0 ||
        VertexCount < 3u ||
        VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES ||
        (VertexBoOffset & 3ULL) != 0ULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    ZeroMemory(&Req, sizeof(Req));
    Ps4KmtInitHeader(&Req.Header,
                     PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO,
                     sizeof(Req));
    Req.TargetBoHandle = TargetBoHandle;
    Req.TargetWidth = TargetWidth;
    Req.TargetHeight = TargetHeight;
    Req.TargetPitchPixels = (TargetPitchPixels != 0) ? TargetPitchPixels : TargetWidth;
    Req.TextureBoHandle = TextureBoHandle;
    Req.TextureWidth = TextureWidth;
    Req.TextureHeight = TextureHeight;
    Req.TexturePitchPixels = TexturePitchPixels;
    Req.VertexBoHandle = VertexBoHandle;
    Req.VertexCount = VertexCount;
    Req.VertexBoOffset = VertexBoOffset;
    Req.ClearColorArgb = ClearColorArgb;
    Req.Flags = Flags;

    Status = Ps4KmtEscape(Device, &Req, sizeof(Req));
    if (!NT_SUCCESS(Status))
        return Status;

    if (OutFence != NULL)
        *OutFence = Req.Fence;
    if (OutDurationUs != NULL)
        *OutDurationUs = Req.DurationUs;
    return STATUS_SUCCESS;
}

LONG
Ps4KmtGfx3dDrawBoEx(
    _Inout_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX Request)
{
    if (Device == NULL || Request == NULL ||
        Request->TargetBoHandle == 0 ||
        Request->TargetWidth == 0 ||
        Request->TargetHeight == 0 ||
        Request->VertexBoHandle == 0 ||
        Request->VertexCount < 3u ||
        Request->VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES ||
        (Request->VertexBoOffset & 3ULL) != 0ULL)
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Request->TargetPitchPixels == 0)
        Request->TargetPitchPixels = Request->TargetWidth;

    Request->Fence = 0;
    Request->DurationUs = 0;
    Request->Reserved0 = 0;
    Ps4KmtInitHeader(&Request->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX,
                     sizeof(*Request));

    return Ps4KmtEscape(Device, Request, sizeof(*Request));
}

LONG
Ps4KmtGfx3dDrawBoEx2(
    _Inout_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_DRAW_BO_EX2 Request)
{
    BOOL ClearOnly;

    if (Device == NULL || Request == NULL ||
        Request->TargetBoHandle == 0 ||
        Request->TargetWidth == 0 ||
        Request->TargetHeight == 0)
    {
        return STATUS_INVALID_PARAMETER;
    }

    ClearOnly = ((Request->Flags & PS4GPU_DRAW_FLAG_CLEAR_ONLY) != 0);
    if (!ClearOnly &&
        (Request->VertexBoHandle == 0 ||
         Request->VertexCount < 3u ||
         Request->VertexCount > PS4GPU_GFX3D_MAX_BO_VERTICES ||
         (Request->VertexBoOffset & 3ULL) != 0ULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Request->TargetPitchPixels == 0)
        Request->TargetPitchPixels = Request->TargetWidth;

    Request->Fence = 0;
    Request->DurationUs = 0;
    Request->Reserved0 = 0;
    Request->Reserved1 = 0;
    Ps4KmtInitHeader(&Request->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_DRAW_BO_EX2,
                     sizeof(*Request));

    return Ps4KmtEscape(Device, Request, sizeof(*Request));
}

static VOID
Ps4KmtInitProgDraw(_Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Request)
{
    Request->Fence = 0;
    Request->DurationUs = 0;
    if ((Request->Cmd.DrawFlags & PS4_3D_DRAW_OCCLUSION) == 0UL)
        Request->OcclusionBoHandle = 0;
    Request->Reserved1 = 0;
    Request->Cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    Request->Cmd.Version = PS4_WDDM_3D_CMD_VERSION;
    Request->Cmd.Size = sizeof(Request->Cmd);
}

LONG
Ps4KmtGfx3dProgDraw(
    _Inout_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_DRAW Request)
{
    if (Device == NULL || Request == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitProgDraw(Request);

    /* Standalone BO commands use hardware escapes until WDDM can retain
     * their BOs and publish the actual ring fence to other BO users. */
    Ps4KmtInitHeader(&Request->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_PROG_DRAW,
                     sizeof(*Request));

    return Ps4KmtEscape(Device, Request, sizeof(*Request));
}

LONG
Ps4KmtGfx3dProgMrt(
    _Inout_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_PROG_MRT Request)
{
    if (Device == NULL || Request == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitProgDraw(&Request->Draw);
    Ps4KmtInitHeader(&Request->Draw.Header, PS4GPU_ESCAPE_OP_GFX3D_PROG_MRT, sizeof(*Request));
    return Ps4KmtEscape(Device, Request, sizeof(*Request));
}

LONG
Ps4KmtGfx3dCompute(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_GFX3D_COMPUTE Compute)
{
    if (Device == NULL || Compute == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Compute->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_COMPUTE,
                     sizeof(*Compute));

    return Ps4KmtEscape(Device, Compute, sizeof(*Compute));
}

LONG
Ps4KmtGfx3dTest(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ PPS4GPU_ESCAPE_GFX3D_TEST OutTest)
{
    if (Device == NULL || OutTest == NULL)
        return STATUS_INVALID_PARAMETER;

    ZeroMemory(OutTest, sizeof(*OutTest));
    Ps4KmtInitHeader(&OutTest->Header,
                     PS4GPU_ESCAPE_OP_GFX3D_TEST,
                     sizeof(*OutTest));

    return Ps4KmtEscape(Device, OutTest, sizeof(*OutTest));
}

LONG
Ps4KmtPresentBo(
    _In_ PPS4KMT_DEVICE Device,
    _Inout_ PPS4GPU_ESCAPE_PRESENT_BO Present)
{
    if (Device == NULL || Present == NULL)
        return STATUS_INVALID_PARAMETER;

    Ps4KmtInitHeader(&Present->Header,
                     PS4GPU_ESCAPE_OP_PRESENT_BO,
                     sizeof(*Present));

    return Ps4KmtEscape(Device, Present, sizeof(*Present));
}

VOID
Ps4KmtGetAdapterLuid(
    _In_ PPS4KMT_DEVICE Device,
    _Out_ LUID *OutLuid)
{
    if (OutLuid == NULL)
        return;

    if (Device == NULL)
    {
        OutLuid->LowPart = 0;
        OutLuid->HighPart = 0;
        return;
    }

    *OutLuid = Device->AdapterLuid;
}

static LONG
Ps4KmtEnsureRenderContextLocked(
    _Inout_ PPS4KMT_DEVICE Device)
{
    D3DKMT_CREATECONTEXT CreateCtx;
    LONG Status;

    if (Device->RenderContext != 0 &&
        Device->RenderCmdBuf != NULL &&
        Device->RenderCmdBufSize >= sizeof(PS4_WDDM_3D_CMD) &&
        Device->RenderAllocList != NULL &&
        Device->RenderAllocListSize >= 1u &&
        Device->RenderPatchList != NULL &&
        Device->RenderPatchListSize >= 1u)
    {
        return STATUS_SUCCESS;
    }

    if (Device->CreateContext == NULL ||
        Device->DestroyContext == NULL ||
        Device->Render == NULL ||
        Device->QueryResourceInfo == NULL ||
        Device->OpenResource == NULL ||
        Device->DestroyAllocation == NULL)
    {
        return STATUS_PROCEDURE_NOT_FOUND;
    }

    if (Device->RenderContext != 0)
    {
        D3DKMT_DESTROYCONTEXT DestroyCtx;

        ZeroMemory(&DestroyCtx, sizeof(DestroyCtx));
        DestroyCtx.hContext = Device->RenderContext;
        Device->DestroyContext(&DestroyCtx);
        Device->RenderContext = 0;
    }

    ZeroMemory(&CreateCtx, sizeof(CreateCtx));
    CreateCtx.hDevice = Device->DeviceHandle;
    CreateCtx.NodeOrdinal = 0;
    CreateCtx.EngineAffinity = 1;
    CreateCtx.ClientHint = D3DKMT_CLIENTHINT_OPENGL;

    Status = Device->CreateContext(&CreateCtx);
    if (!NT_SUCCESS(Status))
        return Status;

    if (CreateCtx.hContext == 0 ||
        CreateCtx.pCommandBuffer == NULL ||
        CreateCtx.CommandBufferSize < sizeof(PS4_WDDM_3D_CMD) ||
        CreateCtx.pAllocationList == NULL ||
        CreateCtx.AllocationListSize < 1u ||
        CreateCtx.pPatchLocationList == NULL ||
        CreateCtx.PatchLocationListSize < 1u)
    {
        if (CreateCtx.hContext != 0)
        {
            D3DKMT_DESTROYCONTEXT DestroyCtx;

            ZeroMemory(&DestroyCtx, sizeof(DestroyCtx));
            DestroyCtx.hContext = CreateCtx.hContext;
            Device->DestroyContext(&DestroyCtx);
        }
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Device->RenderContext = CreateCtx.hContext;
    Device->RenderCmdBuf = CreateCtx.pCommandBuffer;
    Device->RenderCmdBufSize = CreateCtx.CommandBufferSize;
    Device->RenderAllocList = CreateCtx.pAllocationList;
    Device->RenderAllocListSize = CreateCtx.AllocationListSize;
    Device->RenderPatchList = CreateCtx.pPatchLocationList;
    Device->RenderPatchListSize = CreateCtx.PatchLocationListSize;
    return STATUS_SUCCESS;
}

static BOOLEAN
Ps4KmtValidateSharedSurfaceDimensions(
    _In_ ULONG Width,
    _In_ ULONG Height)
{
    return Width != 0 &&
           Height != 0 &&
           Width <= MAXLONG &&
           Height <= MAXLONG &&
           Width <= 0x3FFFFFFFUL;
}

static LONG
Ps4KmtOpenSharedSurfaceEntryLocked(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ HANDLE SharedSurface,
    _In_ ULONG FallbackWidth,
    _In_ ULONG FallbackHeight,
    _Out_ PPS4KMT_SHARED_SURFACE_ENTRY OutEntry)
{
    D3DKMT_QUERYRESOURCEINFO Query;
    D3DKMT_OPENRESOURCE Open;
    D3DDDI_OPENALLOCATIONINFO *AllocInfos = NULL;
    PVOID RuntimeData = NULL;
    PVOID ResourcePrivData = NULL;
    PVOID TotalPrivData = NULL;
    LONG Status;
    ULONG DstWidth = FallbackWidth;
    ULONG DstHeight = FallbackHeight;
    ULONG DstPitchBytes;

    if (!Ps4KmtValidateSharedSurfaceDimensions(FallbackWidth, FallbackHeight))
        return STATUS_INVALID_PARAMETER;
    DstPitchBytes = FallbackWidth * 4u;

    ZeroMemory(OutEntry, sizeof(*OutEntry));

    ZeroMemory(&Query, sizeof(Query));
    Query.hDevice = Device->DeviceHandle;
    Query.hGlobalShare = (D3DKMT_HANDLE)(ULONG_PTR)SharedSurface;
    Status = Device->QueryResourceInfo(&Query);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Query.NumAllocations == 0 || Query.NumAllocations > 64u)
        return STATUS_INVALID_PARAMETER;

    AllocInfos = (D3DDDI_OPENALLOCATIONINFO *)HeapAlloc(
        GetProcessHeap(),
        HEAP_ZERO_MEMORY,
        (SIZE_T)Query.NumAllocations * sizeof(*AllocInfos));
    if (AllocInfos == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Cleanup;
    }

    if (Query.PrivateRuntimeDataSize != 0)
    {
        RuntimeData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Query.PrivateRuntimeDataSize);
        if (RuntimeData == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }
    }
    if (Query.ResourcePrivateDriverDataSize != 0)
    {
        ResourcePrivData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Query.ResourcePrivateDriverDataSize);
        if (ResourcePrivData == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }
    }
    if (Query.TotalPrivateDriverDataSize != 0)
    {
        TotalPrivData = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Query.TotalPrivateDriverDataSize);
        if (TotalPrivData == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Cleanup;
        }
    }

    ZeroMemory(&Open, sizeof(Open));
    Open.hDevice = Device->DeviceHandle;
    Open.hGlobalShare = (D3DKMT_HANDLE)(ULONG_PTR)SharedSurface;
    Open.NumAllocations = Query.NumAllocations;
    Open.pOpenAllocationInfo = AllocInfos;
    Open.pPrivateRuntimeData = RuntimeData;
    Open.PrivateRuntimeDataSize = Query.PrivateRuntimeDataSize;
    Open.pResourcePrivateDriverData = ResourcePrivData;
    Open.ResourcePrivateDriverDataSize = Query.ResourcePrivateDriverDataSize;
    Open.pTotalPrivateDriverDataBuffer = TotalPrivData;
    Open.TotalPrivateDriverDataBufferSize = Query.TotalPrivateDriverDataSize;

    Status = Device->OpenResource(&Open);
    if (!NT_SUCCESS(Status))
        goto Cleanup;

    if (Open.hResource == 0 || AllocInfos[0].hAllocation == 0)
    {
        if (Open.hResource != 0)
        {
            D3DKMT_DESTROYALLOCATION Destroy;

            ZeroMemory(&Destroy, sizeof(Destroy));
            Destroy.hDevice = Device->DeviceHandle;
            Destroy.hResource = Open.hResource;
            Device->DestroyAllocation(&Destroy);
        }
        Status = STATUS_INVALID_HANDLE;
        goto Cleanup;
    }

    if (AllocInfos[0].pPrivateDriverData != NULL)
    {
        if (AllocInfos[0].PrivateDriverDataSize >= SOFTGPU_ALLOCATION_PRIVATE_VERSION_1_SIZE)
        {
            const SOFTGPU_ALLOCATION_PRIVATE_DATA *Priv =
                (const SOFTGPU_ALLOCATION_PRIVATE_DATA *)AllocInfos[0].pPrivateDriverData;

            if (Priv->Magic == SOFTGPU_ALLOCATION_PRIVATE_MAGIC &&
                Ps4KmtValidateSharedSurfaceDimensions(Priv->Width, Priv->Height) &&
                Priv->BitsPerPixel == 32u)
            {
                DstWidth = Priv->Width;
                DstHeight = Priv->Height;
                DstPitchBytes = (Priv->Pitch >= Priv->Width * 4u)
                    ? Priv->Pitch
                    : (Priv->Width * 4u);
            }
        }
        else if (AllocInfos[0].PrivateDriverDataSize >= sizeof(ULONG) * 3u)
        {
            const ULONG *Prefix = (const ULONG *)AllocInfos[0].pPrivateDriverData;

            if (Ps4KmtValidateSharedSurfaceDimensions(Prefix[0], Prefix[1]) &&
                Prefix[2] == 32u)
            {
                DstWidth = Prefix[0];
                DstHeight = Prefix[1];
                DstPitchBytes = Prefix[0] * 4u;
            }
        }
    }

    OutEntry->SharedSurface = SharedSurface;
    OutEntry->hResource = Open.hResource;
    OutEntry->hAllocation = AllocInfos[0].hAllocation;
    OutEntry->Width = DstWidth;
    OutEntry->Height = DstHeight;
    OutEntry->PitchBytes = DstPitchBytes;
    OutEntry->LastUsedSeq = ++Device->SharedSurfaceSeq;
    Status = STATUS_SUCCESS;

Cleanup:
    if (TotalPrivData != NULL)
        HeapFree(GetProcessHeap(), 0, TotalPrivData);
    if (ResourcePrivData != NULL)
        HeapFree(GetProcessHeap(), 0, ResourcePrivData);
    if (RuntimeData != NULL)
        HeapFree(GetProcessHeap(), 0, RuntimeData);
    if (AllocInfos != NULL)
        HeapFree(GetProcessHeap(), 0, AllocInfos);
    return Status;
}

static LONG
Ps4KmtGetOrOpenSharedSurfaceLocked(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ HANDLE SharedSurface,
    _In_ ULONG FallbackWidth,
    _In_ ULONG FallbackHeight,
    _Out_ PPS4KMT_SHARED_SURFACE_ENTRY *OutSlot,
    _Out_ PBOOL OutWasCached)
{
    ULONG Index;
    ULONG EvictIndex = 0;
    ULONGLONG OldestSeq = ~0ULL;
    LONG Status;

    *OutSlot = NULL;
    *OutWasCached = FALSE;

    for (Index = 0; Index < PS4KMT_SHARED_SURFACE_CACHE_SIZE; ++Index)
    {
        PPS4KMT_SHARED_SURFACE_ENTRY Slot = &Device->SharedCache[Index];

        if (Slot->hResource != 0 && Slot->SharedSurface == SharedSurface)
        {
            Slot->LastUsedSeq = ++Device->SharedSurfaceSeq;
            *OutSlot = Slot;
            *OutWasCached = TRUE;
            return STATUS_SUCCESS;
        }
        if (Slot->hResource == 0)
        {
            EvictIndex = Index;
            OldestSeq = 0;
        }
        else if (Slot->LastUsedSeq < OldestSeq)
        {
            OldestSeq = Slot->LastUsedSeq;
            EvictIndex = Index;
        }
    }

    Ps4KmtCloseSharedSurfaceEntryLocked(Device, &Device->SharedCache[EvictIndex]);
    Status = Ps4KmtOpenSharedSurfaceEntryLocked(Device,
                                                SharedSurface,
                                                FallbackWidth,
                                                FallbackHeight,
                                                &Device->SharedCache[EvictIndex]);
    if (!NT_SUCCESS(Status))
        return Status;

    *OutSlot = &Device->SharedCache[EvictIndex];
    return STATUS_SUCCESS;
}

LONG
Ps4KmtPresentBoToSharedSurface(
    _Inout_ PPS4KMT_DEVICE Device,
    _In_ ULONG SrcBoHandle,
    _In_ ULONG SrcPitchBytes,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _In_ HANDLE SharedSurface,
    _In_ ULONG ClientOffsetX,
    _In_ ULONG ClientOffsetY)
{
    PPS4KMT_SHARED_SURFACE_ENTRY Slot = NULL;
    BOOL WasCached = FALSE;
    ULONG Attempt;
    LONG Status;

    if (Device == NULL || Device->DeviceHandle == 0 ||
        SrcBoHandle == 0 || SharedSurface == NULL ||
        !Ps4KmtValidateSharedSurfaceDimensions(Width, Height) ||
        (ULONGLONG)SrcPitchBytes < ((ULONGLONG)Width * 4ULL))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (Device->WaitForIdle == NULL)
        return STATUS_PROCEDURE_NOT_FOUND;

    EnterCriticalSection(&Device->RwLock);
    Status = Ps4KmtDrainSharedCopyLocked(Device);
    if (NT_SUCCESS(Status))
        Status = Ps4KmtEnsureRenderContextLocked(Device);
    if (!NT_SUCCESS(Status))
    {
        LeaveCriticalSection(&Device->RwLock);
        return Status;
    }

    for (Attempt = 0; Attempt < 2u; ++Attempt)
    {
        PS4_WDDM_3D_CMD *Cmd;
        D3DKMT_RENDER Render;
        ULONG DstX = 0;
        ULONG DstY = 0;
        ULONG CopyW;
        ULONG CopyH;

        Status = Ps4KmtGetOrOpenSharedSurfaceLocked(Device,
                                                    SharedSurface,
                                                    Width,
                                                    Height,
                                                    &Slot,
                                                    &WasCached);
        if (!NT_SUCCESS(Status))
            break;

        if (!Ps4KmtValidateSharedSurfaceDimensions(Slot->Width, Slot->Height) ||
            (ULONGLONG)Slot->PitchBytes <
                ((ULONGLONG)Slot->Width * 4ULL))
        {
            Ps4KmtCloseSharedSurfaceEntryLocked(Device, Slot);
            Status = STATUS_INVALID_PARAMETER;
            break;
        }

        /* Client GPU textures (DwmDxGetWindowGpuSurface) match client dimensions;
         * full-window redirection surfaces (DWM_DX_REDIRECTION_GDI_SURFACE) are
         * larger and place the client rectangle at (ClientOffsetX, ClientOffsetY). */
        if ((Slot->Width > Width || Slot->Height > Height) &&
            ClientOffsetX < Slot->Width && ClientOffsetY < Slot->Height &&
            (ClientOffsetX != 0 || ClientOffsetY != 0))
        {
            DstX = ClientOffsetX;
            DstY = ClientOffsetY;
        }

        CopyW = (Width <= (Slot->Width - DstX)) ? Width : (Slot->Width - DstX);
        CopyH = (Height <= (Slot->Height - DstY)) ? Height : (Slot->Height - DstY);
        if (CopyW == 0 || CopyH == 0)
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }

        Cmd = (PS4_WDDM_3D_CMD *)Device->RenderCmdBuf;
        ZeroMemory(Cmd, sizeof(*Cmd));
        Cmd->Magic = PS4_WDDM_3D_CMD_MAGIC;
        Cmd->Version = PS4_WDDM_3D_CMD_VERSION;
        Cmd->Op = PS4_3D_OP_COPY_FROM_BO;
        Cmd->Size = sizeof(*Cmd);
        Cmd->CopyFormat = (ULONG)PS4_3D_FMT_B8G8R8A8_UNORM;
        Cmd->SrcWidth = SrcBoHandle;
        Cmd->SrcHeight = CopyH;
        Cmd->SrcPitchBytes = SrcPitchBytes;
        Cmd->DstWidth = Slot->Width;
        Cmd->DstHeight = Slot->Height;
        Cmd->DstPitchBytes = Slot->PitchBytes;
        Cmd->SrcX = 0;
        Cmd->SrcY = 0;
        Cmd->SrcRight = (LONG)CopyW;
        Cmd->SrcBottom = (LONG)CopyH;
        Cmd->DstX = (LONG)DstX;
        Cmd->DstY = (LONG)DstY;
        Cmd->DstRight = (LONG)(DstX + CopyW);
        Cmd->DstBottom = (LONG)(DstY + CopyH);
        Cmd->CopyWidth = CopyW;
        Cmd->CopyHeight = CopyH;
        Cmd->CopyBpp = 4u;

        ZeroMemory(&Device->RenderAllocList[0], sizeof(Device->RenderAllocList[0]));
        Device->RenderAllocList[0].hAllocation = Slot->hAllocation;
        Device->RenderAllocList[0].WriteOperation = 1;

        ZeroMemory(&Device->RenderPatchList[0], sizeof(Device->RenderPatchList[0]));
        Device->RenderPatchList[0].AllocationIndex = 0;
        Device->RenderPatchList[0].PatchOffset = FIELD_OFFSET(PS4_WDDM_3D_CMD, DstAddress);

        ZeroMemory(&Render, sizeof(Render));
        Render.hContext = Device->RenderContext;
        Render.CommandOffset = 0;
        Render.CommandLength = sizeof(PS4_WDDM_3D_CMD);
        Render.AllocationCount = 1;
        Render.PatchLocationCount = 1;
        Render.NewCommandBufferSize = Device->RenderCmdBufSize;
        Render.NewAllocationListSize = Device->RenderAllocListSize;
        Render.NewPatchLocationListSize = Device->RenderPatchListSize;

        Status = Device->Render(&Render);
        if (NT_SUCCESS(Status))
        {
            if (Render.pNewCommandBuffer != NULL && Render.NewCommandBufferSize >= sizeof(PS4_WDDM_3D_CMD))
            {
                Device->RenderCmdBuf = Render.pNewCommandBuffer;
                Device->RenderCmdBufSize = Render.NewCommandBufferSize;
            }
            if (Render.pNewAllocationList != NULL && Render.NewAllocationListSize >= 1u)
            {
                Device->RenderAllocList = Render.pNewAllocationList;
                Device->RenderAllocListSize = Render.NewAllocationListSize;
            }
            if (Render.pNewPatchLocationList != NULL && Render.NewPatchLocationListSize >= 1u)
            {
                Device->RenderPatchList = Render.pNewPatchLocationList;
                Device->RenderPatchListSize = Render.NewPatchLocationListSize;
            }

            Device->SharedCopyPending = TRUE;
            Status = Ps4KmtDrainSharedCopyLocked(Device);
            break;
        }

        /* On failure with a cached handle (e.g. recycled/recreated shared surface),
         * invalidate the cache slot and retry once. */
        Ps4KmtCloseSharedSurfaceEntryLocked(Device, Slot);
        if (!WasCached)
            break;
    }

    LeaveCriticalSection(&Device->RwLock);
    return Status;
}
