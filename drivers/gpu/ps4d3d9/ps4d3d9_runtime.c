/*
 * PROJECT:     LiberNT PlayStation 4 Native D3D9 WDDM User-Mode Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Native D3D9/9Ex COM runtime frontend for ps4d3d9.dll
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include "initguid.h"
#include "ps4d3d9.h"

#include <stdio.h>
#include <string.h>

typedef struct _PS4_D3D9_RT_RESOURCE PS4_D3D9_RT_RESOURCE;
typedef struct _PS4_D3D9_RT_SHADER PS4_D3D9_RT_SHADER;
typedef struct _PS4_D3D9_RT_DECLARATION PS4_D3D9_RT_DECLARATION;
typedef struct _PS4_D3D9_RT_QUERY PS4_D3D9_RT_QUERY;
typedef struct _PS4_D3D9_RT_SWAPCHAIN PS4_D3D9_RT_SWAPCHAIN;

typedef struct _PS4_D3D9_RUNTIME
{
    IDirect3D9Ex IDirect3D9Ex_iface;
    LONG References;
    BOOL Extended;
    HMODULE UmdModule;
    D3DKMT_HANDLE hAdapter;
    LUID AdapterLuid;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    PS4_D3D9_ADAPTER *DriverAdapter;
    D3DDDI_ADAPTERFUNCS AdapterFuncs;
    D3DDDI_ADAPTERCALLBACKS AdapterCallbacks;
    D3DCAPS9 Caps;
    volatile LONG DeviceCount;
} PS4_D3D9_RUNTIME;

struct _PS4_D3D9_RUNTIME_DEVICE
{
    IDirect3DDevice9Ex IDirect3DDevice9Ex_iface;
    LONG References;
    PS4_D3D9_RUNTIME *Runtime;
    D3DKMT_HANDLE hKmDevice;
    HMODULE RuntimeModule;
    HANDLE hRuntimeDevice;
    HANDLE DriverDeviceHandle;
    PS4_D3D9_DEVICE *DriverDevice;
    D3DDDI_DEVICEFUNCS Funcs;
    D3DDDI_DEVICECALLBACKS Callbacks;
    D3DDEVICE_CREATION_PARAMETERS Creation;
    D3DPRESENT_PARAMETERS Present;
    D3DDISPLAYMODEEX DisplayModeEx;
    IDirect3DSwapChain9Ex *ImplicitSwapChain;
    UINT SwapChainCount;
    UINT MaxFrameLatency;
    INT ThreadPriority;
    BOOL InScene;
    BOOL Lost;
    PS4_D3D9_RT_RESOURCE *RenderTarget;
    PS4_D3D9_RT_RESOURCE *DepthStencil;
    PS4_D3D9_RT_RESOURCE *Streams[PS4D3D9_MAX_VERTEX_STREAMS];
    UINT StreamOffsets[PS4D3D9_MAX_VERTEX_STREAMS];
    UINT StreamStrides[PS4D3D9_MAX_VERTEX_STREAMS];
    PS4_D3D9_RT_RESOURCE *IndexBuffer;
    PS4_D3D9_RT_RESOURCE *Textures[8];
    PS4_D3D9_RT_SHADER *VertexShader;
    PS4_D3D9_RT_SHADER *PixelShader;
    PS4_D3D9_RT_DECLARATION *VertexDeclaration;
    DWORD Fvf;
    D3DVIEWPORT9 Viewport;
    RECT Scissor;
    float NPatchMode;
    BOOL SoftwareVertexProcessing;
    BOOL DriverDestroyCompleted;
    BOOL RuntimeCallbacksDestroyCompleted;
    BOOL KmDeviceDestroyCompleted;
    BOOL TeardownInProgress;
    CRITICAL_SECTION TeardownLock;
    HRESULT (WINAPI *DestroyCallbacks)(HANDLE);
    HRESULT (WINAPI *DestroyContextCallbacks)(HANDLE);
};

typedef enum _PS4_D3D9_RT_RESOURCE_KIND
{
    PS4_RT_RESOURCE_SURFACE = 1,
    PS4_RT_RESOURCE_TEXTURE,
    PS4_RT_RESOURCE_VERTEX_BUFFER,
    PS4_RT_RESOURCE_INDEX_BUFFER,
    PS4_RT_RESOURCE_VIEW
} PS4_D3D9_RT_RESOURCE_KIND;

typedef struct _PS4_D3D9_RT_RESOURCE
{
    void *lpVtbl;
    LONG References;
    PS4_D3D9_RUNTIME_DEVICE *Device;
    PS4_D3D9_RT_RESOURCE_KIND Kind;
    HANDLE hDriverResource;
    D3DRESOURCETYPE Type;
    D3DFORMAT Format;
    D3DPOOL Pool;
    DWORD Usage;
    UINT Width, Height, Depth, Size;
    UINT Subresource;
    UINT SubresourceCount;
    UINT Fvf;
    struct _PS4_D3D9_RT_RESOURCE *Owner;
    DWORD Priority;
    D3DTEXTUREFILTERTYPE AutoFilter;
    DWORD Lod;
    HANDLE SharedHandle;
    VOID *SystemMemory;
    UINT SystemMemoryPitch;
    BOOL SystemMemoryLocked;
    BOOL SystemMemoryReadOnly;
    BOOL ParentOwned;
    volatile LONG BindingReferences;
    volatile LONG OwnsDeviceReference;
} PS4_D3D9_RT_RESOURCE;

typedef struct _PS4_D3D9_RT_SHADER
{
    void *lpVtbl;
    LONG References;
    PS4_D3D9_RUNTIME_DEVICE *Device;
    PS4_GCN_STAGE Stage;
    PS4_D3D9_SHADER *DriverShader;
    BOOL OwnsDeviceReference;
} PS4_D3D9_RT_SHADER;

typedef struct _PS4_D3D9_RT_DECLARATION
{
    IDirect3DVertexDeclaration9 iface;
    LONG References;
    PS4_D3D9_RUNTIME_DEVICE *Device;
    D3DVERTEXELEMENT9 Elements[32];
    UINT Count;
    BOOL Bound;
    volatile LONG OwnsDeviceReference;
} PS4_D3D9_RT_DECLARATION;

typedef struct _PS4_D3D9_RT_QUERY
{
    IDirect3DQuery9 iface;
    LONG References;
    PS4_D3D9_RUNTIME_DEVICE *Device;
    HANDLE hDriverQuery;
    D3DQUERYTYPE Type;
} PS4_D3D9_RT_QUERY;

typedef struct _PS4_D3D9_RT_SWAPCHAIN
{
    IDirect3DSwapChain9Ex iface;
    LONG References;
    PS4_D3D9_RUNTIME_DEVICE *Device;
    D3DPRESENT_PARAMETERS Parameters;
    PS4_D3D9_RT_RESOURCE *BackBuffer;
    UINT PresentCount;
    UINT MaxFrameLatency;
    BOOL ParentOwned;
} PS4_D3D9_RT_SWAPCHAIN;

static struct IDirect3D9ExVtbl Ps4D3d9RuntimeVtbl;
static struct IDirect3DDevice9ExVtbl Ps4D3d9DeviceVtbl;
static struct IDirect3DSurface9Vtbl Ps4D3d9SurfaceVtbl;
static struct IDirect3DTexture9Vtbl Ps4D3d9TextureVtbl;
static struct IDirect3DVertexBuffer9Vtbl Ps4D3d9VertexBufferVtbl;
static struct IDirect3DIndexBuffer9Vtbl Ps4D3d9IndexBufferVtbl;
static struct IDirect3DVertexShader9Vtbl Ps4D3d9VertexShaderVtbl;
static struct IDirect3DPixelShader9Vtbl Ps4D3d9PixelShaderVtbl;
static struct IDirect3DVertexDeclaration9Vtbl Ps4D3d9DeclarationVtbl;
static struct IDirect3DQuery9Vtbl Ps4D3d9QueryVtbl;
static struct IDirect3DSwapChain9ExVtbl Ps4D3d9SwapChainVtbl;

static HRESULT Ps4D3d9CreateSwapChain(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    D3DPRESENT_PARAMETERS *Parameters,
    BOOL ParentOwned,
    PS4_D3D9_RT_SWAPCHAIN **Out);
static HRESULT WINAPI Ps4D3d9DeviceCreateDepthStencilSurface(
    IDirect3DDevice9Ex *Iface,
    UINT Width,
    UINT Height,
    D3DFORMAT Format,
    D3DMULTISAMPLE_TYPE MultiSample,
    DWORD MultiSampleQuality,
    BOOL Discard,
    IDirect3DSurface9 **Surface,
    HANDLE *SharedHandle);
static HRESULT WINAPI Ps4D3d9DeviceSetDepthStencil(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *Surface);
static ULONG Ps4D3d9ResourceBindAddRef(
    PS4_D3D9_RT_RESOURCE *Resource);
static ULONG Ps4D3d9ResourceBindRelease(
    PS4_D3D9_RT_RESOURCE *Resource);
static HRESULT WINAPI Ps4D3d9DeviceSetStreamSource(
    IDirect3DDevice9Ex *Iface,
    UINT Stream,
    IDirect3DVertexBuffer9 *Buffer,
    UINT Offset,
    UINT Stride);
static HRESULT WINAPI Ps4D3d9DeviceSetRenderTarget(
    IDirect3DDevice9Ex *Iface,
    DWORD Index,
    IDirect3DSurface9 *Surface);

static PS4_D3D9_RUNTIME *
Ps4D3d9RuntimeFrom(IDirect3D9Ex *Iface)
{
    return CONTAINING_RECORD(Iface, PS4_D3D9_RUNTIME, IDirect3D9Ex_iface);
}

static PS4_D3D9_RUNTIME_DEVICE *
Ps4D3d9RuntimeDeviceFrom(IDirect3DDevice9Ex *Iface)
{
    return CONTAINING_RECORD(
        Iface, PS4_D3D9_RUNTIME_DEVICE, IDirect3DDevice9Ex_iface);
}

static HRESULT
Ps4D3d9StatusToHr(NTSTATUS Status)
{
    return Status >= 0 ? S_OK : HRESULT_FROM_NT(Status);
}

static HRESULT APIENTRY
Ps4D3d9QueryAdapterCallback(HANDLE hAdapter, CONST D3DDDICB_QUERYADAPTERINFO *Info)
{
    D3DKMT_QUERYADAPTERINFO Query;
    NTSTATUS Status;

    if (Info == NULL)
        return E_INVALIDARG;
    ZeroMemory(&Query, sizeof(Query));
    Query.hAdapter = (D3DKMT_HANDLE)(ULONG_PTR)hAdapter;
    Query.Type = KMTQAITYPE_UMDRIVERPRIVATE;
    Query.pPrivateDriverData = Info->pPrivateDriverData;
    Query.PrivateDriverDataSize = Info->PrivateDriverDataSize;
    Status = D3DKMTQueryAdapterInfo(&Query);
    return Ps4D3d9StatusToHr(Status);
}

static HRESULT APIENTRY
Ps4D3d9MultisampleCallback(
    HANDLE hAdapter,
    D3DDDICB_GETMULTISAMPLEMETHODLIST *Methods)
{
    (VOID)hAdapter;
    if (Methods == NULL)
        return E_INVALIDARG;
    Methods->MethodCount = 0;
    return S_OK;
}

static HRESULT
Ps4D3d9GetDisplayMode(
    const PS4_D3D9_RUNTIME *Runtime,
    D3DDISPLAYMODE *Mode)
{
    HDC Dc;

    if (Runtime == NULL || Mode == NULL)
        return E_INVALIDARG;
    Dc = GetDC(NULL);
    if (Dc == NULL)
        return E_FAIL;
    ZeroMemory(Mode, sizeof(*Mode));
    Mode->Width = GetDeviceCaps(Dc, HORZRES);
    Mode->Height = GetDeviceCaps(Dc, VERTRES);
    Mode->RefreshRate = GetDeviceCaps(Dc, VREFRESH);
    Mode->Format = GetDeviceCaps(Dc, BITSPIXEL) <= 16 ?
        D3DFMT_R5G6B5 : D3DFMT_X8R8G8B8;
    ReleaseDC(NULL, Dc);
    return Mode->Width != 0 && Mode->Height != 0 ?
        S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9RuntimeQueryInterface(IDirect3D9Ex *Iface, REFIID Iid, void **Out)
{
    PS4_D3D9_RUNTIME *Runtime = Ps4D3d9RuntimeFrom(Iface);

    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3D9) ||
        (Runtime->Extended && IsEqualGUID(Iid, &IID_IDirect3D9Ex)))
    {
        InterlockedIncrement(&Runtime->References);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4D3d9RuntimeAddRef(IDirect3D9Ex *Iface)
{
    return InterlockedIncrement(
        &Ps4D3d9RuntimeFrom(Iface)->References);
}

static ULONG WINAPI
Ps4D3d9RuntimeRelease(IDirect3D9Ex *Iface)
{
    PS4_D3D9_RUNTIME *Runtime = Ps4D3d9RuntimeFrom(Iface);
    ULONG References = InterlockedDecrement(&Runtime->References);

    if (References == 0)
    {
        D3DKMT_CLOSEADAPTER Close = {Runtime->hAdapter};
        if (Runtime->DriverAdapter != NULL &&
            Runtime->AdapterFuncs.pfnCloseAdapter != NULL)
            (VOID)Runtime->AdapterFuncs.pfnCloseAdapter(
                (HANDLE)Runtime->DriverAdapter);
        if (Runtime->hAdapter != 0)
            (VOID)D3DKMTCloseAdapter(&Close);
        /* The D3D9 runtime may execute this destructor through ps4d3d9.dll.
         * Pin the module until process shutdown rather than unloading the
         * code page that owns the current call. */
        Runtime->UmdModule = NULL;
        HeapFree(GetProcessHeap(), 0, Runtime);
    }
    return References;
}

static HRESULT WINAPI
Ps4D3d9RegisterSoftwareDevice(IDirect3D9Ex *Iface, void *Init)
{
    (VOID)Iface;
    (VOID)Init;
    return D3DERR_INVALIDCALL;
}

static UINT WINAPI
Ps4D3d9GetAdapterCount(IDirect3D9Ex *Iface)
{
    (VOID)Iface;
    return 1;
}

static HRESULT WINAPI
Ps4D3d9GetAdapterIdentifier(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    DWORD Flags,
    D3DADAPTER_IDENTIFIER9 *Identifier)
{
    PS4_D3D9_RUNTIME *Runtime = Ps4D3d9RuntimeFrom(Iface);

    (VOID)Flags;
    if (Adapter != 0 || Identifier == NULL)
        return D3DERR_INVALIDCALL;
    ZeroMemory(Identifier, sizeof(*Identifier));
    lstrcpynA(Identifier->Driver, "ps4d3d9.dll",
              sizeof(Identifier->Driver));
    lstrcpynA(Identifier->Description,
              "LiberNT PS4 Native D3D9 WDDM", sizeof(Identifier->Description));
    lstrcpynA(Identifier->DeviceName, "\\\\.\\DISPLAY1",
              sizeof(Identifier->DeviceName));
    Identifier->VendorId = Runtime->DriverAdapter->PciVendorId;
    Identifier->DeviceId = Runtime->DriverAdapter->PciDeviceId;
    Identifier->SubSysId = 0;
    Identifier->Revision = 0;
    Identifier->WHQLLevel = 0;
    return S_OK;
}

static UINT WINAPI
Ps4D3d9GetAdapterModeCount(IDirect3D9Ex *Iface, UINT Adapter, D3DFORMAT Format)
{
    (VOID)Iface;
    return Adapter == 0 &&
        (Format == D3DFMT_X8R8G8B8 || Format == D3DFMT_R5G6B5) ? 1u : 0u;
}

static HRESULT WINAPI
Ps4D3d9EnumAdapterModes(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DFORMAT Format,
    UINT Index,
    D3DDISPLAYMODE *Mode)
{
    HRESULT Hr;

    if (Adapter != 0 || Index != 0 ||
        (Format != D3DFMT_X8R8G8B8 && Format != D3DFMT_R5G6B5) ||
        Mode == NULL)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9GetDisplayMode(Ps4D3d9RuntimeFrom(Iface), Mode);
    if (SUCCEEDED(Hr))
        Mode->Format = Format;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9GetAdapterDisplayMode(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDISPLAYMODE *Mode)
{
    if (Adapter != 0)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9GetDisplayMode(Ps4D3d9RuntimeFrom(Iface), Mode);
}

static HRESULT WINAPI
Ps4D3d9CheckDeviceType(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DFORMAT Display,
    D3DFORMAT BackBuffer,
    BOOL Windowed)
{
    (VOID)Iface;
    (VOID)Windowed;
    return Adapter == 0 && Type == D3DDEVTYPE_HAL &&
        (Display == D3DFMT_X8R8G8B8 || Display == D3DFMT_R5G6B5) &&
        (BackBuffer == D3DFMT_X8R8G8B8 || BackBuffer == D3DFMT_A8R8G8B8 ||
         BackBuffer == D3DFMT_R5G6B5) ?
        S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9CheckDeviceFormat(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DFORMAT AdapterFormat,
    DWORD Usage,
    D3DRESOURCETYPE Resource,
    D3DFORMAT Format)
{
    UINT Bytes;
    BOOL Block;

    (VOID)AdapterFormat;
    (VOID)Usage;
    (VOID)Resource;
    if (Adapter != 0 || Type != D3DDEVTYPE_HAL)
        return D3DERR_NOTAVAILABLE;
    (VOID)Ps4D3d9MapFormat((D3DDDIFORMAT)Format, &Bytes, &Block);
    return Bytes != 0 ? S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9CheckDeviceMultiSampleType(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DFORMAT Format,
    BOOL Windowed,
    D3DMULTISAMPLE_TYPE MultiSample,
    DWORD *Quality)
{
    (VOID)Iface;
    (VOID)Format;
    (VOID)Windowed;
    if (Adapter != 0 || Type != D3DDEVTYPE_HAL)
        return D3DERR_NOTAVAILABLE;
    if (Quality != NULL)
        *Quality = MultiSample == D3DMULTISAMPLE_NONE ? 1u : 0u;
    return MultiSample == D3DMULTISAMPLE_NONE ?
        S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9CheckDepthStencilMatch(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DFORMAT AdapterFormat,
    D3DFORMAT RenderTarget,
    D3DFORMAT DepthStencil)
{
    UINT Bytes;
    BOOL Block;

    (VOID)Iface;
    (VOID)AdapterFormat;
    if (Adapter != 0 || Type != D3DDEVTYPE_HAL ||
        (RenderTarget != D3DFMT_X8R8G8B8 &&
         RenderTarget != D3DFMT_A8R8G8B8))
        return D3DERR_NOTAVAILABLE;
    (VOID)Ps4D3d9MapFormat(
        (D3DDDIFORMAT)DepthStencil, &Bytes, &Block);
    return Bytes != 0 &&
        (DepthStencil == D3DFMT_D16 || DepthStencil == D3DFMT_D24S8) ?
        S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9CheckDeviceFormatConversion(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DFORMAT Source,
    D3DFORMAT Destination)
{
    (VOID)Iface;
    return Adapter == 0 && Type == D3DDEVTYPE_HAL &&
        Source == Destination ? S_OK : D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9GetDeviceCaps(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    D3DCAPS9 *Caps)
{
    PS4_D3D9_RUNTIME *Runtime = Ps4D3d9RuntimeFrom(Iface);
    if (Adapter != 0 || Type != D3DDEVTYPE_HAL || Caps == NULL)
        return D3DERR_INVALIDCALL;
    *Caps = Runtime->Caps;
    return S_OK;
}

static HRESULT
Ps4D3d9CreateRuntimeDeviceObject(
    PS4_D3D9_RUNTIME *Runtime,
    UINT Adapter,
    D3DDEVTYPE Type,
    HWND FocusWindow,
    DWORD Flags,
    D3DPRESENT_PARAMETERS *Parameters,
    D3DDISPLAYMODEEX *Mode,
    IDirect3DDevice9Ex **Out)
{
    PS4_D3D9_RUNTIME_DEVICE *Device = NULL;
    D3DKMT_CREATEDEVICE CreateDevice;
    D3DDDIARG_CREATEDEVICE Ddi;
    PS4_D3D9_RT_SWAPCHAIN *SwapChain = NULL;
    IDirect3DSurface9 *DepthStencil = NULL;
    typedef HRESULT (WINAPI *CREATE_CALLBACKS_EX2)(
        D3DKMT_HANDLE, D3DKMT_HANDLE, UINT, UINT,
        D3DDDI_DEVICECALLBACKS *, HANDLE *);
    typedef HRESULT (WINAPI *CREATE_CALLBACKS_EX)(
        D3DKMT_HANDLE, D3DKMT_HANDLE, UINT,
        D3DDDI_DEVICECALLBACKS *, HANDLE *);
    typedef HRESULT (WINAPI *DESTROY_CALLBACKS)(HANDLE);
    CREATE_CALLBACKS_EX2 CreateCallbacksEx2;
    CREATE_CALLBACKS_EX CreateCallbacksEx;
    NTSTATUS Status;
    HRESULT Hr;

    if (Out != NULL)
        *Out = NULL;
    if (Adapter != 0 || Type != D3DDEVTYPE_HAL ||
        Parameters == NULL || Out == NULL ||
        !Ps4D3d9CreateFlagsValid(Flags) ||
        !Ps4D3d9PresentParametersValid(
            Parameters->Flags, Parameters->Windowed,
            Parameters->EnableAutoDepthStencil,
            Parameters->PresentationInterval,
            Parameters->FullScreen_RefreshRateInHz) ||
        Runtime == NULL || Runtime->DeviceCount >= 64)
        return D3DERR_INVALIDCALL;
    Device = (PS4_D3D9_RUNTIME_DEVICE *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Device));
    if (Device == NULL)
        return E_OUTOFMEMORY;
    InitializeCriticalSection(&Device->TeardownLock);
    Device->IDirect3DDevice9Ex_iface.lpVtbl = &Ps4D3d9DeviceVtbl;
    Device->References = 1;
    Device->Runtime = Runtime;
    Device->Present = *Parameters;
    Device->Creation.AdapterOrdinal = Adapter;
    Device->Creation.DeviceType = Type;
    Device->Creation.hFocusWindow = FocusWindow;
    Device->Creation.BehaviorFlags = Flags;
    Device->SoftwareVertexProcessing =
        (Flags & D3DCREATE_SOFTWARE_VERTEXPROCESSING) != 0;
    Device->MaxFrameLatency = 3;
    Device->Viewport.Width = max(Parameters->BackBufferWidth, 1u);
    Device->Viewport.Height = max(Parameters->BackBufferHeight, 1u);
    Device->Viewport.MinZ = 0.0f;
    Device->Viewport.MaxZ = 1.0f;
    Device->Scissor.right = Device->Viewport.Width;
    Device->Scissor.bottom = Device->Viewport.Height;
    if (Mode != NULL)
        Device->DisplayModeEx = *Mode;
    IDirect3D9Ex_AddRef(&Runtime->IDirect3D9Ex_iface);

    ZeroMemory(&CreateDevice, sizeof(CreateDevice));
    CreateDevice.hAdapter = Runtime->hAdapter;
    Status = D3DKMTCreateDevice(&CreateDevice);
    if (Status < 0)
    {
        Hr = Ps4D3d9StatusToHr(Status);
        goto FailRuntime;
    }
    Device->hKmDevice = CreateDevice.hDevice;
    Device->RuntimeModule = LoadLibraryW(L"d3dumdrt.dll");
    if (Device->RuntimeModule == NULL)
    {
        Hr = HRESULT_FROM_WIN32(GetLastError());
        goto FailKm;
    }
    CreateCallbacksEx2 = (CREATE_CALLBACKS_EX2)GetProcAddress(
        Device->RuntimeModule, "D3DUmdRtCreateDeviceCallbacksEx2");
    CreateCallbacksEx = (CREATE_CALLBACKS_EX)GetProcAddress(
        Device->RuntimeModule, "D3DUmdRtCreateDeviceCallbacksEx");
    Device->DestroyCallbacks = (DESTROY_CALLBACKS)GetProcAddress(
        Device->RuntimeModule, "D3DUmdRtDestroyDeviceCallbacks");
    if ((CreateCallbacksEx2 == NULL && CreateCallbacksEx == NULL) ||
        Device->DestroyCallbacks == NULL)
    {
        Hr = E_NOINTERFACE;
        goto FailModule;
    }
    Hr = CreateCallbacksEx2 != NULL ?
        CreateCallbacksEx2(
            Runtime->hAdapter, Device->hKmDevice,
            1u, (UINT)sizeof(Device->Callbacks),
            &Device->Callbacks, &Device->hRuntimeDevice) :
        CreateCallbacksEx(
            Runtime->hAdapter, Device->hKmDevice, 1u,
            &Device->Callbacks, &Device->hRuntimeDevice);
    if (FAILED(Hr))
        goto FailModule;

    ZeroMemory(&Ddi, sizeof(Ddi));
    Ddi.hDevice = Device->hRuntimeDevice;
    Ddi.Interface = PS4_D3D9_DDI_INTERFACE_VERSION;
    Ddi.Version = PS4_D3D9_DDI_INTERFACE_VERSION;
    Ddi.pCallbacks = &Device->Callbacks;
    Ddi.pDeviceFuncs = &Device->Funcs;
    if (Runtime->AdapterFuncs.pfnCreateDevice == NULL)
    {
        Hr = E_NOINTERFACE;
        goto FailCallbacks;
    }
    Hr = Runtime->AdapterFuncs.pfnCreateDevice(
        (HANDLE)Runtime->DriverAdapter, &Ddi);
    if (FAILED(Hr))
        goto FailCallbacks;
    Device->DriverDeviceHandle = Ddi.hDevice;
    Device->DriverDevice = Ps4D3d9DeviceFromHandle(
        Device->DriverDeviceHandle);
    if (Device->DriverDevice == NULL)
    {
        Hr = E_FAIL;
        goto FailCallbacks;
    }
    Hr = Ps4D3d9CreateSwapChain(
        Device, Parameters, TRUE, &SwapChain);
    if (FAILED(Hr))
        goto FailDdi;
    Device->ImplicitSwapChain = &SwapChain->iface;
    Device->Present = SwapChain->Parameters;
    Device->SwapChainCount = 1;
    {
        D3DDDIARG_SETRENDERTARGET Target;
        D3DDDIARG_VIEWPORTINFO Viewport;
        ZeroMemory(&Target, sizeof(Target));
        Target.hRenderTarget = SwapChain->BackBuffer->hDriverResource;
        if (Device->Funcs.pfnSetRenderTarget != NULL)
            Hr = Device->Funcs.pfnSetRenderTarget(
                Device->DriverDeviceHandle, &Target);
        if (FAILED(Hr))
            goto FailSwapchain;
        Ps4D3d9ResourceBindAddRef(SwapChain->BackBuffer);
        Device->RenderTarget = SwapChain->BackBuffer;
        Device->DriverDevice->Viewport = Device->Viewport;
        ZeroMemory(&Viewport, sizeof(Viewport));
        Viewport.X = Device->Viewport.X;
        Viewport.Y = Device->Viewport.Y;
        Viewport.Width = Device->Viewport.Width;
        Viewport.Height = Device->Viewport.Height;
        if (Device->Funcs.pfnSetViewport == NULL)
        {
            Hr = E_NOINTERFACE;
            goto FailSwapchain;
        }
        Hr = Device->Funcs.pfnSetViewport(
            Device->DriverDeviceHandle, &Viewport);
        if (FAILED(Hr))
            goto FailSwapchain;
    }
    if (Parameters->EnableAutoDepthStencil)
    {
        Hr = Ps4D3d9DeviceCreateDepthStencilSurface(
            &Device->IDirect3DDevice9Ex_iface,
            SwapChain->Parameters.BackBufferWidth,
            SwapChain->Parameters.BackBufferHeight,
            Parameters->AutoDepthStencilFormat,
            Parameters->MultiSampleType,
            Parameters->MultiSampleQuality,
            FALSE, &DepthStencil, NULL);
        if (FAILED(Hr))
            goto FailSwapchain;
        Hr = Ps4D3d9DeviceSetDepthStencil(
            &Device->IDirect3DDevice9Ex_iface, DepthStencil);
        if (FAILED(Hr))
            goto FailSwapchain;
    }
    InterlockedIncrement(&Runtime->DeviceCount);
    *Out = &Device->IDirect3DDevice9Ex_iface;
    if (DepthStencil != NULL)
        IDirect3DSurface9_Release(DepthStencil);
    return S_OK;

FailSwapchain:
    if (DepthStencil != NULL)
    {
        (VOID)Ps4D3d9DeviceSetDepthStencil(
            &Device->IDirect3DDevice9Ex_iface, NULL);
        IDirect3DSurface9_Release(DepthStencil);
    }
    IDirect3DSwapChain9Ex_Release(Device->ImplicitSwapChain);
    Device->ImplicitSwapChain = NULL;
FailDdi:
    if (Device->DriverDeviceHandle != NULL &&
        Device->Funcs.pfnDestroyDevice != NULL)
        (VOID)Device->Funcs.pfnDestroyDevice(
            Device->DriverDeviceHandle);
    Device->DriverDeviceHandle = NULL;
FailCallbacks:
    if (Device->hRuntimeDevice != NULL &&
        Device->DestroyCallbacks != NULL)
        (VOID)Device->DestroyCallbacks(Device->hRuntimeDevice);
    Device->hRuntimeDevice = NULL;
FailModule:
    if (Device->RuntimeModule != NULL)
        FreeLibrary(Device->RuntimeModule);
    Device->RuntimeModule = NULL;
FailKm:
    if (Device->hKmDevice != 0)
    {
        D3DKMT_DESTROYDEVICE Destroy = {Device->hKmDevice};
        (VOID)D3DKMTDestroyDevice(&Destroy);
    }
FailRuntime:
    IDirect3D9Ex_Release(&Runtime->IDirect3D9Ex_iface);
    DeleteCriticalSection(&Device->TeardownLock);
    HeapFree(GetProcessHeap(), 0, Device);
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9RuntimeCreateDevice(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    HWND FocusWindow,
    DWORD Flags,
    D3DPRESENT_PARAMETERS *Parameters,
    IDirect3DDevice9 **Out)
{
    IDirect3DDevice9Ex *DeviceEx = NULL;
    HRESULT Hr;

    if (Out == NULL)
        return E_POINTER;
    *Out = NULL;
    Hr = Ps4D3d9CreateRuntimeDeviceObject(
        Ps4D3d9RuntimeFrom(Iface), Adapter, Type,
        FocusWindow, Flags, Parameters, NULL, &DeviceEx);
    if (SUCCEEDED(Hr))
        *Out = (IDirect3DDevice9 *)DeviceEx;
    return Hr;
}

static HMONITOR WINAPI
Ps4D3d9GetAdapterMonitor(IDirect3D9Ex *Iface, UINT Adapter)
{
    (VOID)Iface;
    return Adapter == 0 ? MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY) : NULL;
}

static UINT WINAPI
Ps4D3d9RuntimeGetAdapterModeCountEx(
    IDirect3D9Ex *Iface, UINT Adapter,
    const D3DDISPLAYMODEFILTER *Filter)
{
    (VOID)Iface;
    return Adapter == 0 && Filter != NULL &&
           Filter->Size == sizeof(*Filter) &&
           (Filter->Format == D3DFMT_X8R8G8B8 ||
            Filter->Format == D3DFMT_R5G6B5) ? 1u : 0u;
}

static HRESULT WINAPI
Ps4D3d9RuntimeEnumAdapterModesEx(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    const D3DDISPLAYMODEFILTER *Filter,
    UINT Index,
    D3DDISPLAYMODEEX *Mode)
{
    D3DDISPLAYMODE Display;
    HRESULT Hr;
    if (Adapter != 0 || Index != 0 || Filter == NULL ||
        Filter->Size != sizeof(*Filter) || Mode == NULL ||
        Mode->Size != sizeof(*Mode))
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9GetDisplayMode(
        Ps4D3d9RuntimeFrom(Iface), &Display);
    if (SUCCEEDED(Hr))
    {
        Mode->Width = Display.Width;
        Mode->Height = Display.Height;
        Mode->RefreshRate = Display.RefreshRate;
        Mode->Format = Display.Format;
        Mode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9RuntimeGetAdapterDisplayModeEx(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDISPLAYMODEEX *Mode,
    D3DDISPLAYROTATION *Rotation)
{
    D3DDISPLAYMODE Display;
    HRESULT Hr;
    if (Adapter != 0 || Mode == NULL || Mode->Size != sizeof(*Mode))
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9GetDisplayMode(
        Ps4D3d9RuntimeFrom(Iface), &Display);
    if (SUCCEEDED(Hr))
    {
        Mode->Width = Display.Width;
        Mode->Height = Display.Height;
        Mode->RefreshRate = Display.RefreshRate;
        Mode->Format = Display.Format;
        Mode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
        if (Rotation != NULL)
            *Rotation = D3DDISPLAYROTATION_IDENTITY;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9RuntimeCreateDeviceEx(
    IDirect3D9Ex *Iface,
    UINT Adapter,
    D3DDEVTYPE Type,
    HWND FocusWindow,
    DWORD Flags,
    D3DPRESENT_PARAMETERS *Parameters,
    D3DDISPLAYMODEEX *Mode,
    IDirect3DDevice9Ex **Device)
{
    return Ps4D3d9CreateRuntimeDeviceObject(
        Ps4D3d9RuntimeFrom(Iface), Adapter, Type,
        FocusWindow, Flags, Parameters, Mode, Device);
}

static HRESULT WINAPI
Ps4D3d9RuntimeGetAdapterLuid(
    IDirect3D9Ex *Iface, UINT Adapter, LUID *Luid)
{
    if (Adapter != 0 || Luid == NULL)
        return D3DERR_INVALIDCALL;
    *Luid = Ps4D3d9RuntimeFrom(Iface)->AdapterLuid;
    return S_OK;
}

static struct IDirect3D9ExVtbl Ps4D3d9RuntimeVtbl =
{
    Ps4D3d9RuntimeQueryInterface,
    Ps4D3d9RuntimeAddRef,
    Ps4D3d9RuntimeRelease,
    Ps4D3d9RegisterSoftwareDevice,
    Ps4D3d9GetAdapterCount,
    Ps4D3d9GetAdapterIdentifier,
    Ps4D3d9GetAdapterModeCount,
    Ps4D3d9EnumAdapterModes,
    Ps4D3d9GetAdapterDisplayMode,
    Ps4D3d9CheckDeviceType,
    Ps4D3d9CheckDeviceFormat,
    Ps4D3d9CheckDeviceMultiSampleType,
    Ps4D3d9CheckDepthStencilMatch,
    Ps4D3d9CheckDeviceFormatConversion,
    Ps4D3d9GetDeviceCaps,
    Ps4D3d9GetAdapterMonitor,
    Ps4D3d9RuntimeCreateDevice,
    Ps4D3d9RuntimeGetAdapterModeCountEx,
    Ps4D3d9RuntimeEnumAdapterModesEx,
    Ps4D3d9RuntimeGetAdapterDisplayModeEx,
    Ps4D3d9RuntimeCreateDeviceEx,
    Ps4D3d9RuntimeGetAdapterLuid
};

static D3DDDI_POOL
Ps4D3d9Pool(D3DPOOL Pool)
{
    switch (Pool)
    {
        case D3DPOOL_SYSTEMMEM: return D3DDDIPOOL_SYSTEMMEM;
        case D3DPOOL_DEFAULT:
        case D3DPOOL_MANAGED:
        case D3DPOOL_SCRATCH:
            return D3DDDIPOOL_VIDEOMEMORY;
        default:
            return (D3DDDI_POOL)0;
    }
}

static HRESULT
Ps4D3d9CreateRuntimeResource(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    PS4_D3D9_RT_RESOURCE_KIND Kind,
    D3DRESOURCETYPE Type,
    UINT Width,
    UINT Height,
    UINT Depth,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    UINT Fvf,
    D3DVERTEXELEMENT9 *Unused,
    BOOL Primary,
    PS4_D3D9_RT_RESOURCE **Out)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    D3DDDIARG_CREATERESOURCE Args;
    D3DDDI_SURFACEINFO Surfaces[PS4D3D9_MAX_SUBRESOURCES];
    HRESULT Hr;

    (VOID)Unused;
    if (Out != NULL)
        *Out = NULL;
    if (Device == NULL || Out == NULL ||
        Device->Funcs.pfnCreateResource == NULL ||
        Width == 0 || Height == 0 || Depth == 0 || Levels == 0)
        return E_INVALIDARG;
    Resource = (PS4_D3D9_RT_RESOURCE *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Resource));
    if (Resource == NULL)
        return E_OUTOFMEMORY;
    Resource->References = 1;
    Resource->Device = Device;
    Resource->Kind = Kind;
    Resource->Type = Type;
    Resource->Format = Format;
    Resource->Pool = Pool;
    Resource->Usage = Usage;
    Resource->Width = Width;
    Resource->Height = Height;
    Resource->Depth = Depth;
    Resource->Size = Kind == PS4_RT_RESOURCE_VERTEX_BUFFER ||
                     Kind == PS4_RT_RESOURCE_INDEX_BUFFER ? Width : 0;
    Resource->SubresourceCount = Levels;
    Resource->Fvf = Fvf;
    Resource->Priority = 0x7fffffffUL;
    Resource->AutoFilter = D3DTEXF_LINEAR;
    switch (Kind)
    {
        case PS4_RT_RESOURCE_TEXTURE: Resource->lpVtbl = (void *)&Ps4D3d9TextureVtbl; break;
        case PS4_RT_RESOURCE_VERTEX_BUFFER: Resource->lpVtbl = (void *)&Ps4D3d9VertexBufferVtbl; break;
        case PS4_RT_RESOURCE_INDEX_BUFFER: Resource->lpVtbl = (void *)&Ps4D3d9IndexBufferVtbl; break;
        default: Resource->lpVtbl = (void *)&Ps4D3d9SurfaceVtbl; break;
    }

    ZeroMemory(Surfaces, sizeof(Surfaces));
    if (Levels > ARRAYSIZE(Surfaces))
    {
        HeapFree(GetProcessHeap(), 0, Resource);
        return E_INVALIDARG;
    }
    for (UINT Level = 0; Level < Levels; ++Level)
    {
        Surfaces[Level].Width = max(Width >> Level, 1u);
        Surfaces[Level].Height = max(Height >> Level, 1u);
        Surfaces[Level].Depth = max(Depth >> Level, 1u);
    }
    ZeroMemory(&Args, sizeof(Args));
    Args.Format = (D3DDDIFORMAT)Format;
    if (Kind == PS4_RT_RESOURCE_VERTEX_BUFFER)
        Args.Format = D3DDDIFMT_VERTEXDATA;
    Args.Pool = Ps4D3d9Pool(Pool);
    if (Args.Pool == 0)
    {
        HeapFree(GetProcessHeap(), 0, Resource);
        return D3DERR_INVALIDCALL;
    }
    Args.MultisampleType = D3DDDIMULTISAMPLE_NONE;
    Args.MultisampleQuality = 0;
    Args.pSurfList = Surfaces;
    Args.SurfCount = Levels;
    Args.MipLevels = Levels;
    Args.Fvf = Fvf;
    Args.hResource = (HANDLE)Resource;
    Args.Flags.RenderTarget = (Usage & D3DUSAGE_RENDERTARGET) != 0;
    Args.Flags.ZBuffer = (Usage & D3DUSAGE_DEPTHSTENCIL) != 0;
    Args.Flags.Texture = Type == D3DRTYPE_TEXTURE ||
                         Type == D3DRTYPE_CUBETEXTURE ||
                         Type == D3DRTYPE_VOLUMETEXTURE;
    Args.Flags.VertexBuffer = Kind == PS4_RT_RESOURCE_VERTEX_BUFFER;
    Args.Flags.IndexBuffer = Kind == PS4_RT_RESOURCE_INDEX_BUFFER;
    Args.Flags.Dynamic = (Usage & D3DUSAGE_DYNAMIC) != 0;
    Args.Flags.Primary = Primary;
    Args.Rotation = D3DDDI_ROTATION_IDENTITY;
    Args.VidPnSourceId = Device->Runtime->VidPnSourceId;
    Hr = Device->Funcs.pfnCreateResource(
        Device->DriverDeviceHandle, &Args);
    if (FAILED(Hr))
    {
        HeapFree(GetProcessHeap(), 0, Resource);
        return Hr;
    }
    Resource->hDriverResource = Args.hResource;
    Resource->OwnsDeviceReference = TRUE;
    if (Resource->ParentOwned == FALSE)
        InterlockedIncrement(&Device->References);
    *Out = Resource;
    return S_OK;
}

static HRESULT
Ps4D3d9FinalizeRuntimeResource(PS4_D3D9_RT_RESOURCE *Resource)
{
    PS4_D3D9_RUNTIME_DEVICE *Device;
    HRESULT Hr = S_OK;

    if (Resource == NULL)
        return E_INVALIDARG;
    Device = Resource->Device;
    if (Resource->Owner != NULL)
        return E_INVALIDARG;
    {
        UINT Index;
        if (Device->RenderTarget == Resource)
        {
            D3DDDIARG_SETRENDERTARGET Args = {0};
            (VOID)Device->Funcs.pfnSetRenderTarget(
                Device->DriverDeviceHandle, &Args);
            Device->RenderTarget = NULL;
        }
        if (Device->DepthStencil == Resource)
        {
            D3DDDIARG_SETDEPTHSTENCIL Args = {0};
            (VOID)Device->Funcs.pfnSetDepthStencil(
                Device->DriverDeviceHandle, &Args);
            Device->DepthStencil = NULL;
        }
        if (Device->IndexBuffer == Resource)
        {
            D3DDDIARG_SETINDICES Args = {0};
            Args.Stride = 2;
            (VOID)Device->Funcs.pfnSetIndices(
                Device->DriverDeviceHandle, &Args);
            Device->IndexBuffer = NULL;
        }
        for (Index = 0; Index < ARRAYSIZE(Device->Streams); ++Index)
            if (Device->Streams[Index] == Resource)
            {
                D3DDDIARG_SETSTREAMSOURCE Args = {0};
                Args.Stream = Index;
                (VOID)Device->Funcs.pfnSetStreamSource(
                    Device->DriverDeviceHandle, &Args);
                Device->Streams[Index] = NULL;
            }
        for (Index = 0; Index < ARRAYSIZE(Device->Textures); ++Index)
            if (Device->Textures[Index] == Resource)
            {
                (VOID)Device->Funcs.pfnSetTexture(
                    Device->DriverDeviceHandle, Index, NULL);
                Device->Textures[Index] = NULL;
            }
    }
    if (Resource->hDriverResource != NULL)
    {
        if (Device->Funcs.pfnDestroyResource == NULL)
            return E_NOTIMPL;
        Hr = Device->Funcs.pfnDestroyResource(
            Device->DriverDeviceHandle, Resource->hDriverResource);
        if (FAILED(Hr))
        {
            if (Device->DriverDevice != NULL)
            {
                Device->DriverDevice->LastError = Hr;
                ++Device->DriverDevice->LastErrorGeneration;
            }
            return Hr;
        }
        Resource->hDriverResource = NULL;
    }
    HeapFree(GetProcessHeap(), 0, Resource);
    return S_OK;
}

static ULONG WINAPI
Ps4D3d9ResourceAddRef(void *Iface)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    PS4_D3D9_RUNTIME_DEVICE *Device = Resource->Device;
    ULONG References;

    EnterCriticalSection(&Device->TeardownLock);
    References = InterlockedIncrement(&Resource->References);
    if (Resource->Owner == NULL &&
        InterlockedCompareExchange(
            &Resource->OwnsDeviceReference, 1, 0) == 0)
        IDirect3DDevice9Ex_AddRef(
            &Device->IDirect3DDevice9Ex_iface);
    LeaveCriticalSection(&Device->TeardownLock);
    return References;
}

static ULONG
Ps4D3d9ResourceBindAddRef(PS4_D3D9_RT_RESOURCE *Resource)
{
    ULONG References;

    InterlockedIncrement(&Resource->BindingReferences);
    References = InterlockedIncrement(&Resource->References);
    return References;
}

static ULONG WINAPI
Ps4D3d9ResourceRelease(void *Iface)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    PS4_D3D9_RUNTIME_DEVICE *Device = Resource->Device;
    PS4_D3D9_RT_RESOURCE *Owner = NULL;
    ULONG References;
    BOOL ReleaseDevice = FALSE;

    EnterCriticalSection(&Device->TeardownLock);
    References = InterlockedDecrement(&Resource->References);
    if (References != 0)
    {
        LONG BindingReferences =
            InterlockedCompareExchange(
                &Resource->BindingReferences, 0, 0);
        LONG InternalReferences =
            BindingReferences + (Resource->ParentOwned ? 1L : 0L);
        if (InternalReferences != 0 &&
            References == (ULONG)InternalReferences &&
            InterlockedCompareExchange(
                &Resource->OwnsDeviceReference, 0, 1) != 0)
            ReleaseDevice = TRUE;
        LeaveCriticalSection(&Device->TeardownLock);
        if (ReleaseDevice)
            IDirect3DDevice9Ex_Release(
                &Device->IDirect3DDevice9Ex_iface);
        return References;
    }

    if (Resource->Owner != NULL)
    {
        Owner = Resource->Owner;
        HeapFree(GetProcessHeap(), 0, Resource);
        LeaveCriticalSection(&Device->TeardownLock);
        IDirect3DTexture9_Release((IDirect3DTexture9 *)Owner);
        return 0;
    }

    if (InterlockedCompareExchange(
            &Resource->OwnsDeviceReference, 0, 1) != 0)
        ReleaseDevice = TRUE;
    for (;;)
    {
        HRESULT Hr = Ps4D3d9FinalizeRuntimeResource(Resource);
        if (SUCCEEDED(Hr))
            break;
        if (Device->Funcs.pfnFlush != NULL)
            (VOID)Device->Funcs.pfnFlush(
                Device->DriverDeviceHandle);
        Sleep(1);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    if (ReleaseDevice)
        IDirect3DDevice9Ex_Release(
            &Device->IDirect3DDevice9Ex_iface);
    return 0;
}

static ULONG
Ps4D3d9ResourceBindRelease(PS4_D3D9_RT_RESOURCE *Resource)
{
    InterlockedDecrement(&Resource->BindingReferences);
    return Ps4D3d9ResourceRelease((void *)Resource);
}

static HRESULT
Ps4D3d9ResourceQueryInterface(
    void *Iface,
    REFIID Iid,
    void **Out,
    const GUID *Expected)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3DResource9) ||
        (Expected != NULL && IsEqualGUID(Iid, Expected)))
    {
        Ps4D3d9ResourceAddRef(Iface);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI
Ps4D3d9ResourceGetDevice(void *Iface, IDirect3DDevice9 **Device)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Device == NULL)
        return E_POINTER;
    *Device = (IDirect3DDevice9 *)&Resource->Device->IDirect3DDevice9Ex_iface;
    IDirect3DDevice9_AddRef(*Device);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9ResourceSetPrivateData(
    void *Iface, REFGUID Guid, const void *Data, DWORD Size, DWORD Flags)
{
    (VOID)Iface; (VOID)Guid; (VOID)Data; (VOID)Size; (VOID)Flags;
    return E_NOTIMPL;
}

static HRESULT WINAPI
Ps4D3d9ResourceGetPrivateData(void *Iface, REFGUID Guid, void *Data, DWORD *Size)
{
    (VOID)Iface; (VOID)Guid; (VOID)Data; (VOID)Size;
    return D3DERR_NOTFOUND;
}

static HRESULT WINAPI
Ps4D3d9ResourceFreePrivateData(void *Iface, REFGUID Guid)
{
    (VOID)Iface; (VOID)Guid;
    return D3DERR_NOTFOUND;
}

static DWORD WINAPI
Ps4D3d9ResourceSetPriority(void *Iface, DWORD Priority)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    DWORD Old = Resource->Priority;
    Resource->Priority = Priority;
    return Old;
}

static DWORD WINAPI
Ps4D3d9ResourceGetPriority(void *Iface)
{
    return ((PS4_D3D9_RT_RESOURCE *)Iface)->Priority;
}

static VOID WINAPI
Ps4D3d9ResourcePreLoad(void *Iface)
{
    (VOID)Iface;
}

static D3DRESOURCETYPE WINAPI
Ps4D3d9ResourceGetType(void *Iface)
{
    return ((PS4_D3D9_RT_RESOURCE *)Iface)->Type;
}

static HRESULT
Ps4D3d9UploadSystemMemory(PS4_D3D9_RT_RESOURCE *Resource)
{
    PS4_D3D9_RT_RESOURCE *Owner = Resource->Owner != NULL ?
        Resource->Owner : Resource;
    D3DDDIARG_LOCK Lock;
    UINT BytesPerPixel, Row;
    BOOL BlockCompressed;
    HRESULT Hr;

    if (Owner->SystemMemory == NULL)
        return S_OK;
    if (Ps4D3d9MapFormat(
            (D3DDDIFORMAT)Owner->Format,
            &BytesPerPixel, &BlockCompressed) ==
            PS4_3D_FMT_UNKNOWN ||
        BlockCompressed ||
        Owner->SubresourceCount != 1u ||
        Owner->Device->Funcs.pfnLock == NULL ||
        Owner->Device->Funcs.pfnUnlock == NULL)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Lock, sizeof(Lock));
    Lock.hResource = Owner->hDriverResource;
    Lock.SubResourceIndex = 0;
    Hr = Owner->Device->Funcs.pfnLock(
        Owner->Device->DriverDeviceHandle, &Lock);
    if (FAILED(Hr))
        return Hr;
    for (Row = 0; Row < Owner->Height; ++Row)
        CopyMemory(
            (BYTE *)Lock.pSurfData + (SIZE_T)Row * Lock.Pitch,
            (const BYTE *)Owner->SystemMemory +
                (SIZE_T)Row * Owner->SystemMemoryPitch,
            (SIZE_T)Owner->Width * BytesPerPixel);
    {
        D3DDDIARG_UNLOCK Unlock = {0};
        Unlock.hResource = Owner->hDriverResource;
        Unlock.SubResourceIndex = 0;
        Hr = Owner->Device->Funcs.pfnUnlock(
            Owner->Device->DriverDeviceHandle, &Unlock);
    }
    return Hr;
}

static HRESULT
Ps4D3d9BindSystemMemory(
    PS4_D3D9_RT_RESOURCE *Resource,
    HANDLE Memory)
{
    UINT BytesPerPixel;
    BOOL BlockCompressed;

    if (Resource == NULL || Memory == NULL ||
        Resource->SubresourceCount != 1u ||
        Resource->Pool != D3DPOOL_SYSTEMMEM ||
        Ps4D3d9MapFormat(
            (D3DDDIFORMAT)Resource->Format,
            &BytesPerPixel, &BlockCompressed) ==
            PS4_3D_FMT_UNKNOWN ||
        BlockCompressed ||
        Resource->Width > UINT_MAX / BytesPerPixel)
        return D3DERR_INVALIDCALL;
    Resource->SystemMemory = (VOID *)(ULONG_PTR)Memory;
    Resource->SystemMemoryPitch = Resource->Width * BytesPerPixel;
    return Ps4D3d9UploadSystemMemory(Resource);
}

static HRESULT
Ps4D3d9ResourceLock(
    PS4_D3D9_RT_RESOURCE *Resource,
    UINT Subresource,
    DWORD Flags,
    void **Data,
    UINT *Pitch,
    UINT *SlicePitch)
{
    PS4_D3D9_RT_RESOURCE *Owner;
    D3DDDIARG_LOCK Lock;
    HRESULT Hr;

    if (Resource == NULL || Subresource >= Resource->SubresourceCount ||
        Data == NULL || Resource->Device->Funcs.pfnLock == NULL)
        return E_INVALIDARG;
    Owner = Resource->Owner != NULL ? Resource->Owner : Resource;
    if (Owner->SystemMemory != NULL)
    {
        EnterCriticalSection(&Owner->Device->TeardownLock);
        if (Subresource != 0 || Owner->SystemMemoryLocked)
        {
            LeaveCriticalSection(&Owner->Device->TeardownLock);
            return D3DERR_INVALIDCALL;
        }
        Owner->SystemMemoryLocked = TRUE;
        Owner->SystemMemoryReadOnly =
            (Flags & D3DLOCK_READONLY) != 0;
        *Data = Owner->SystemMemory;
        if (Pitch != NULL)
            *Pitch = Owner->SystemMemoryPitch;
        if (SlicePitch != NULL)
            *SlicePitch = Owner->SystemMemoryPitch *
                          Owner->Height;
        LeaveCriticalSection(&Owner->Device->TeardownLock);
        return S_OK;
    }
    ZeroMemory(&Lock, sizeof(Lock));
    Lock.hResource = Resource->hDriverResource;
    Lock.SubResourceIndex = Subresource;
    Lock.Flags.ReadOnly = (Flags & D3DLOCK_READONLY) != 0;
    Lock.Flags.Discard = (Flags & D3DLOCK_DISCARD) != 0;
    Lock.Flags.DoNotWait = (Flags & D3DLOCK_DONOTWAIT) != 0;
    Hr = Resource->Device->Funcs.pfnLock(
        Resource->Device->DriverDeviceHandle, &Lock);
    if (SUCCEEDED(Hr))
    {
        *Data = Lock.pSurfData;
        if (Pitch != NULL)
            *Pitch = Lock.Pitch;
        if (SlicePitch != NULL)
            *SlicePitch = Lock.SlicePitch;
    }
    return Hr;
}

static HRESULT
Ps4D3d9ResourceUnlock(PS4_D3D9_RT_RESOURCE *Resource, UINT Subresource)
{
    PS4_D3D9_RT_RESOURCE *Owner;
    D3DDDIARG_UNLOCK Unlock;
    if (Resource == NULL || Resource->Device->Funcs.pfnUnlock == NULL ||
        Subresource >= Resource->SubresourceCount)
        return E_INVALIDARG;
    Owner = Resource->Owner != NULL ? Resource->Owner : Resource;
    if (Owner->SystemMemory != NULL)
    {
        HRESULT Hr = S_OK;
        EnterCriticalSection(&Owner->Device->TeardownLock);
        if (Subresource != 0 || !Owner->SystemMemoryLocked)
        {
            LeaveCriticalSection(&Owner->Device->TeardownLock);
            return D3DERR_INVALIDCALL;
        }
        if (!Owner->SystemMemoryReadOnly)
            Hr = Ps4D3d9UploadSystemMemory(Owner);
        if (SUCCEEDED(Hr))
        {
            Owner->SystemMemoryLocked = FALSE;
            Owner->SystemMemoryReadOnly = FALSE;
        }
        LeaveCriticalSection(&Owner->Device->TeardownLock);
        return Hr;
    }
    ZeroMemory(&Unlock, sizeof(Unlock));
    Unlock.hResource = Resource->hDriverResource;
    Unlock.SubResourceIndex = Subresource;
    return Resource->Device->Funcs.pfnUnlock(
        Resource->Device->DriverDeviceHandle, &Unlock);
}

static HRESULT WINAPI
Ps4D3d9SurfaceQueryInterface(IDirect3DSurface9 *Iface, REFIID Iid, void **Out)
{
    return Ps4D3d9ResourceQueryInterface(
        Iface, Iid, Out, &IID_IDirect3DSurface9);
}

static ULONG WINAPI
Ps4D3d9SurfaceAddRef(IDirect3DSurface9 *Iface)
{
    return Ps4D3d9ResourceAddRef(Iface);
}

static ULONG WINAPI
Ps4D3d9SurfaceRelease(IDirect3DSurface9 *Iface)
{
    return Ps4D3d9ResourceRelease(Iface);
}

static HRESULT WINAPI
Ps4D3d9SurfaceGetContainer(
    IDirect3DSurface9 *Iface, REFIID Iid, void **Container)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Container == NULL)
        return E_POINTER;
    if (Resource->Owner != NULL)
        return IDirect3DTexture9_QueryInterface(
            (IDirect3DTexture9 *)Resource->Owner, Iid, Container);
    *Container = NULL;
    return E_NOINTERFACE;
}

static HRESULT WINAPI
Ps4D3d9SurfaceGetDesc(IDirect3DSurface9 *Iface, D3DSURFACE_DESC *Desc)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Desc == NULL)
        return E_POINTER;
    ZeroMemory(Desc, sizeof(*Desc));
    Desc->Format = Resource->Format;
    Desc->Type = Resource->Type;
    Desc->Usage = Resource->Usage;
    Desc->Pool = Resource->Pool;
    Desc->MultiSampleType = D3DMULTISAMPLE_NONE;
    Desc->MultiSampleQuality = 0;
    Desc->Width = Resource->Width >> Resource->Subresource;
    Desc->Height = Resource->Height >> Resource->Subresource;
    if (Desc->Width == 0)
        Desc->Width = 1;
    if (Desc->Height == 0)
        Desc->Height = 1;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SurfaceLockRect(
    IDirect3DSurface9 *Iface,
    D3DLOCKED_RECT *Locked,
    const RECT *Rect,
    DWORD Flags)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    HRESULT Hr;
    UINT BytesPerPixel, LevelWidth, LevelHeight;
    BOOL BlockCompressed;
    if (Locked == NULL)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9ResourceLock(
        Resource, Resource->Subresource, Flags,
        (void **)&Locked->pBits, (UINT *)&Locked->Pitch, NULL);
    if (SUCCEEDED(Hr) && Rect != NULL)
    {
        LevelWidth = max(Resource->Width >> Resource->Subresource, 1u);
        LevelHeight = max(Resource->Height >> Resource->Subresource, 1u);
        if (Rect->left < 0 || Rect->top < 0 ||
            Rect->right > (LONG)LevelWidth ||
            Rect->bottom > (LONG)LevelHeight ||
            Ps4D3d9MapFormat(
                (D3DDDIFORMAT)Resource->Format,
                &BytesPerPixel, &BlockCompressed) ==
                PS4_3D_FMT_UNKNOWN ||
            BlockCompressed)
        {
            (VOID)Ps4D3d9ResourceUnlock(
                Resource, Resource->Subresource);
            return D3DERR_INVALIDCALL;
        }
        Locked->pBits =
            (BYTE *)Locked->pBits +
            (SIZE_T)Rect->top * (SIZE_T)Locked->Pitch +
            (SIZE_T)Rect->left * BytesPerPixel;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9SurfaceUnlockRect(IDirect3DSurface9 *Iface)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    return Ps4D3d9ResourceUnlock(Resource, Resource->Subresource);
}

static HRESULT WINAPI
Ps4D3d9SurfaceGetDC(IDirect3DSurface9 *Iface, HDC *Dc)
{
    (VOID)Iface; (VOID)Dc;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9SurfaceReleaseDC(IDirect3DSurface9 *Iface, HDC Dc)
{
    (VOID)Iface; (VOID)Dc;
    return D3DERR_INVALIDCALL;
}

static struct IDirect3DSurface9Vtbl Ps4D3d9SurfaceVtbl =
{
    Ps4D3d9SurfaceQueryInterface,
    Ps4D3d9SurfaceAddRef,
    Ps4D3d9SurfaceRelease,
    (HRESULT (WINAPI *)(IDirect3DSurface9 *, IDirect3DDevice9 **))Ps4D3d9ResourceGetDevice,
    (HRESULT (WINAPI *)(IDirect3DSurface9 *, REFGUID, const void *, DWORD, DWORD))Ps4D3d9ResourceSetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DSurface9 *, REFGUID, void *, DWORD *))Ps4D3d9ResourceGetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DSurface9 *, REFGUID))Ps4D3d9ResourceFreePrivateData,
    (DWORD (WINAPI *)(IDirect3DSurface9 *, DWORD))Ps4D3d9ResourceSetPriority,
    (DWORD (WINAPI *)(IDirect3DSurface9 *))Ps4D3d9ResourceGetPriority,
    (void (WINAPI *)(IDirect3DSurface9 *))Ps4D3d9ResourcePreLoad,
    (D3DRESOURCETYPE (WINAPI *)(IDirect3DSurface9 *))Ps4D3d9ResourceGetType,
    Ps4D3d9SurfaceGetContainer,
    Ps4D3d9SurfaceGetDesc,
    Ps4D3d9SurfaceLockRect,
    Ps4D3d9SurfaceUnlockRect,
    Ps4D3d9SurfaceGetDC,
    Ps4D3d9SurfaceReleaseDC
};

static HRESULT WINAPI
Ps4D3d9TextureQueryInterface(
    IDirect3DTexture9 *Iface, REFIID Iid, void **Out)
{
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IDirect3DBaseTexture9))
    {
        Ps4D3d9ResourceAddRef(Iface);
        *Out = Iface;
        return S_OK;
    }
    return Ps4D3d9ResourceQueryInterface(
        Iface, Iid, Out, &IID_IDirect3DTexture9);
}

static ULONG WINAPI
Ps4D3d9TextureAddRef(IDirect3DTexture9 *Iface)
{
    return Ps4D3d9ResourceAddRef(Iface);
}

static ULONG WINAPI
Ps4D3d9TextureRelease(IDirect3DTexture9 *Iface)
{
    return Ps4D3d9ResourceRelease(Iface);
}

static DWORD WINAPI
Ps4D3d9TextureSetLod(IDirect3DTexture9 *Iface, DWORD Lod)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    DWORD Old = Resource->Lod;
    Resource->Lod = Lod;
    return Old;
}

static DWORD WINAPI
Ps4D3d9TextureGetLod(IDirect3DTexture9 *Iface)
{
    return ((PS4_D3D9_RT_RESOURCE *)Iface)->Lod;
}

static DWORD WINAPI
Ps4D3d9TextureGetLevelCount(IDirect3DTexture9 *Iface)
{
    return ((PS4_D3D9_RT_RESOURCE *)Iface)->SubresourceCount;
}

static HRESULT WINAPI
Ps4D3d9TextureSetAutoFilter(
    IDirect3DTexture9 *Iface, D3DTEXTUREFILTERTYPE Filter)
{
    ((PS4_D3D9_RT_RESOURCE *)Iface)->AutoFilter = Filter;
    return S_OK;
}

static D3DTEXTUREFILTERTYPE WINAPI
Ps4D3d9TextureGetAutoFilter(IDirect3DTexture9 *Iface)
{
    return ((PS4_D3D9_RT_RESOURCE *)Iface)->AutoFilter;
}

static VOID WINAPI
Ps4D3d9TextureGenerateMips(IDirect3DTexture9 *Iface)
{
    (VOID)Iface;
}

static HRESULT WINAPI
Ps4D3d9TextureGetLevelDesc(
    IDirect3DTexture9 *Iface, UINT Level, D3DSURFACE_DESC *Desc)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    PS4_D3D9_RT_RESOURCE View = {0};
    if (Level >= Resource->SubresourceCount)
        return D3DERR_INVALIDCALL;
    View.lpVtbl = (void *)&Ps4D3d9SurfaceVtbl;
    View.Width = Resource->Width;
    View.Height = Resource->Height;
    View.Subresource = Level;
    View.Type = D3DRTYPE_SURFACE;
    View.Format = Resource->Format;
    View.Usage = Resource->Usage;
    View.Pool = Resource->Pool;
    return Ps4D3d9SurfaceGetDesc((IDirect3DSurface9 *)&View, Desc);
}

static HRESULT WINAPI
Ps4D3d9TextureGetSurfaceLevel(
    IDirect3DTexture9 *Iface, UINT Level, IDirect3DSurface9 **Surface)
{
    PS4_D3D9_RT_RESOURCE *Texture = (PS4_D3D9_RT_RESOURCE *)Iface;
    PS4_D3D9_RT_RESOURCE *View;

    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    if (Level >= Texture->SubresourceCount)
        return D3DERR_INVALIDCALL;
    View = (PS4_D3D9_RT_RESOURCE *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*View));
    if (View == NULL)
        return E_OUTOFMEMORY;
    View->lpVtbl = (void *)&Ps4D3d9SurfaceVtbl;
    View->References = 1;
    View->Device = Texture->Device;
    View->Kind = PS4_RT_RESOURCE_VIEW;
    View->hDriverResource = Texture->hDriverResource;
    View->Type = D3DRTYPE_SURFACE;
    View->Format = Texture->Format;
    View->Pool = Texture->Pool;
    View->Usage = Texture->Usage;
    View->Width = Texture->Width;
    View->Height = Texture->Height;
    View->Depth = 1;
    View->Subresource = Level;
    View->SubresourceCount = Texture->SubresourceCount;
    View->Owner = Texture;
    View->ParentOwned = FALSE;
    IDirect3DTexture9_AddRef(Iface);
    *Surface = (IDirect3DSurface9 *)View;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9TextureLockRect(
    IDirect3DTexture9 *Iface,
    UINT Level,
    D3DLOCKED_RECT *Locked,
    const RECT *Rect,
    DWORD Flags)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    HRESULT Hr;
    UINT BytesPerPixel, LevelWidth, LevelHeight;
    BOOL BlockCompressed;
    if (Locked == NULL || Level >= Resource->SubresourceCount)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9ResourceLock(
        Resource, Level, Flags, (void **)&Locked->pBits,
        (UINT *)&Locked->Pitch, NULL);
    if (SUCCEEDED(Hr) && Rect != NULL)
    {
        LevelWidth = max(Resource->Width >> Level, 1u);
        LevelHeight = max(Resource->Height >> Level, 1u);
        if (Rect->left < 0 || Rect->top < 0 ||
            Rect->right > (LONG)LevelWidth ||
            Rect->bottom > (LONG)LevelHeight ||
            Ps4D3d9MapFormat(
                (D3DDDIFORMAT)Resource->Format,
                &BytesPerPixel, &BlockCompressed) ==
                PS4_3D_FMT_UNKNOWN ||
            BlockCompressed)
        {
            (VOID)Ps4D3d9ResourceUnlock(Resource, Level);
            return D3DERR_INVALIDCALL;
        }
        Locked->pBits =
            (BYTE *)Locked->pBits +
            (SIZE_T)Rect->top * (SIZE_T)Locked->Pitch +
            (SIZE_T)Rect->left * BytesPerPixel;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9TextureUnlockRect(IDirect3DTexture9 *Iface, UINT Level)
{
    return Ps4D3d9ResourceUnlock((PS4_D3D9_RT_RESOURCE *)Iface, Level);
}

static HRESULT WINAPI
Ps4D3d9TextureAddDirtyRect(IDirect3DTexture9 *Iface, const RECT *Dirty)
{
    (VOID)Iface;
    (VOID)Dirty;
    return S_OK;
}

static struct IDirect3DTexture9Vtbl Ps4D3d9TextureVtbl =
{
    Ps4D3d9TextureQueryInterface,
    Ps4D3d9TextureAddRef,
    Ps4D3d9TextureRelease,
    (HRESULT (WINAPI *)(IDirect3DTexture9 *, IDirect3DDevice9 **))Ps4D3d9ResourceGetDevice,
    (HRESULT (WINAPI *)(IDirect3DTexture9 *, REFGUID, const void *, DWORD, DWORD))Ps4D3d9ResourceSetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DTexture9 *, REFGUID, void *, DWORD *))Ps4D3d9ResourceGetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DTexture9 *, REFGUID))Ps4D3d9ResourceFreePrivateData,
    (DWORD (WINAPI *)(IDirect3DTexture9 *, DWORD))Ps4D3d9ResourceSetPriority,
    (DWORD (WINAPI *)(IDirect3DTexture9 *))Ps4D3d9ResourceGetPriority,
    (void (WINAPI *)(IDirect3DTexture9 *))Ps4D3d9ResourcePreLoad,
    (D3DRESOURCETYPE (WINAPI *)(IDirect3DTexture9 *))Ps4D3d9ResourceGetType,
    Ps4D3d9TextureSetLod,
    Ps4D3d9TextureGetLod,
    Ps4D3d9TextureGetLevelCount,
    Ps4D3d9TextureSetAutoFilter,
    Ps4D3d9TextureGetAutoFilter,
    Ps4D3d9TextureGenerateMips,
    Ps4D3d9TextureGetLevelDesc,
    Ps4D3d9TextureGetSurfaceLevel,
    Ps4D3d9TextureLockRect,
    Ps4D3d9TextureUnlockRect,
    Ps4D3d9TextureAddDirtyRect
};

static HRESULT WINAPI
Ps4D3d9VertexBufferQueryInterface(
    IDirect3DVertexBuffer9 *Iface, REFIID Iid, void **Out)
{
    return Ps4D3d9ResourceQueryInterface(
        Iface, Iid, Out, &IID_IDirect3DVertexBuffer9);
}

static ULONG WINAPI
Ps4D3d9VertexBufferAddRef(IDirect3DVertexBuffer9 *Iface)
{
    return Ps4D3d9ResourceAddRef(Iface);
}

static ULONG WINAPI
Ps4D3d9VertexBufferRelease(IDirect3DVertexBuffer9 *Iface)
{
    return Ps4D3d9ResourceRelease(Iface);
}

static HRESULT WINAPI
Ps4D3d9BufferLock(
    IDirect3DResource9 *Iface,
    UINT Offset,
    UINT Size,
    void **Data,
    DWORD Flags,
    UINT *Pitch,
    UINT ResourceSize)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    void *Base = NULL;
    HRESULT Hr;
    if (Data == NULL || Offset >= ResourceSize ||
        (Size != 0 && Size > ResourceSize - Offset))
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9ResourceLock(
        Resource, 0, Flags, &Base, Pitch, NULL);
    if (SUCCEEDED(Hr))
        *Data = (BYTE *)Base + Offset;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9VertexBufferLock(
    IDirect3DVertexBuffer9 *Iface,
    UINT Offset,
    UINT Size,
    void **Data,
    DWORD Flags)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    return Ps4D3d9BufferLock(
        (IDirect3DResource9 *)Iface, Offset, Size, Data, Flags,
        NULL, Resource->Size);
}

static HRESULT WINAPI
Ps4D3d9VertexBufferUnlock(IDirect3DVertexBuffer9 *Iface)
{
    return Ps4D3d9ResourceUnlock((PS4_D3D9_RT_RESOURCE *)Iface, 0);
}

static HRESULT WINAPI
Ps4D3d9VertexBufferGetDesc(
    IDirect3DVertexBuffer9 *Iface, D3DVERTEXBUFFER_DESC *Desc)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Desc == NULL)
        return E_POINTER;
    ZeroMemory(Desc, sizeof(*Desc));
    Desc->Format = D3DFMT_VERTEXDATA;
    Desc->Type = D3DRTYPE_VERTEXBUFFER;
    Desc->Usage = Resource->Usage;
    Desc->Pool = Resource->Pool;
    Desc->Size = Resource->Size;
    Desc->FVF = Resource->Fvf;
    return S_OK;
}

static struct IDirect3DVertexBuffer9Vtbl Ps4D3d9VertexBufferVtbl =
{
    Ps4D3d9VertexBufferQueryInterface,
    Ps4D3d9VertexBufferAddRef,
    Ps4D3d9VertexBufferRelease,
    (HRESULT (WINAPI *)(IDirect3DVertexBuffer9 *, IDirect3DDevice9 **))Ps4D3d9ResourceGetDevice,
    (HRESULT (WINAPI *)(IDirect3DVertexBuffer9 *, REFGUID, const void *, DWORD, DWORD))Ps4D3d9ResourceSetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DVertexBuffer9 *, REFGUID, void *, DWORD *))Ps4D3d9ResourceGetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DVertexBuffer9 *, REFGUID))Ps4D3d9ResourceFreePrivateData,
    (DWORD (WINAPI *)(IDirect3DVertexBuffer9 *, DWORD))Ps4D3d9ResourceSetPriority,
    (DWORD (WINAPI *)(IDirect3DVertexBuffer9 *))Ps4D3d9ResourceGetPriority,
    (void (WINAPI *)(IDirect3DVertexBuffer9 *))Ps4D3d9ResourcePreLoad,
    (D3DRESOURCETYPE (WINAPI *)(IDirect3DVertexBuffer9 *))Ps4D3d9ResourceGetType,
    Ps4D3d9VertexBufferLock,
    Ps4D3d9VertexBufferUnlock,
    Ps4D3d9VertexBufferGetDesc
};

static HRESULT WINAPI
Ps4D3d9IndexBufferQueryInterface(
    IDirect3DIndexBuffer9 *Iface, REFIID Iid, void **Out)
{
    return Ps4D3d9ResourceQueryInterface(
        Iface, Iid, Out, &IID_IDirect3DIndexBuffer9);
}

static ULONG WINAPI
Ps4D3d9IndexBufferAddRef(IDirect3DIndexBuffer9 *Iface)
{
    return Ps4D3d9ResourceAddRef(Iface);
}

static ULONG WINAPI
Ps4D3d9IndexBufferRelease(IDirect3DIndexBuffer9 *Iface)
{
    return Ps4D3d9ResourceRelease(Iface);
}

static HRESULT WINAPI
Ps4D3d9IndexBufferLock(
    IDirect3DIndexBuffer9 *Iface,
    UINT Offset,
    UINT Size,
    void **Data,
    DWORD Flags)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    return Ps4D3d9BufferLock(
        (IDirect3DResource9 *)Iface, Offset, Size, Data, Flags,
        NULL, Resource->Size);
}

static HRESULT WINAPI
Ps4D3d9IndexBufferUnlock(IDirect3DIndexBuffer9 *Iface)
{
    return Ps4D3d9ResourceUnlock((PS4_D3D9_RT_RESOURCE *)Iface, 0);
}

static HRESULT WINAPI
Ps4D3d9IndexBufferGetDesc(
    IDirect3DIndexBuffer9 *Iface, D3DINDEXBUFFER_DESC *Desc)
{
    PS4_D3D9_RT_RESOURCE *Resource = (PS4_D3D9_RT_RESOURCE *)Iface;
    if (Desc == NULL)
        return E_POINTER;
    ZeroMemory(Desc, sizeof(*Desc));
    Desc->Format = Resource->Format;
    Desc->Type = D3DRTYPE_INDEXBUFFER;
    Desc->Usage = Resource->Usage;
    Desc->Pool = Resource->Pool;
    Desc->Size = Resource->Size;
    return S_OK;
}

static struct IDirect3DIndexBuffer9Vtbl Ps4D3d9IndexBufferVtbl =
{
    Ps4D3d9IndexBufferQueryInterface,
    Ps4D3d9IndexBufferAddRef,
    Ps4D3d9IndexBufferRelease,
    (HRESULT (WINAPI *)(IDirect3DIndexBuffer9 *, IDirect3DDevice9 **))Ps4D3d9ResourceGetDevice,
    (HRESULT (WINAPI *)(IDirect3DIndexBuffer9 *, REFGUID, const void *, DWORD, DWORD))Ps4D3d9ResourceSetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DIndexBuffer9 *, REFGUID, void *, DWORD *))Ps4D3d9ResourceGetPrivateData,
    (HRESULT (WINAPI *)(IDirect3DIndexBuffer9 *, REFGUID))Ps4D3d9ResourceFreePrivateData,
    (DWORD (WINAPI *)(IDirect3DIndexBuffer9 *, DWORD))Ps4D3d9ResourceSetPriority,
    (DWORD (WINAPI *)(IDirect3DIndexBuffer9 *))Ps4D3d9ResourceGetPriority,
    (void (WINAPI *)(IDirect3DIndexBuffer9 *))Ps4D3d9ResourcePreLoad,
    (D3DRESOURCETYPE (WINAPI *)(IDirect3DIndexBuffer9 *))Ps4D3d9ResourceGetType,
    Ps4D3d9IndexBufferLock,
    Ps4D3d9IndexBufferUnlock,
    Ps4D3d9IndexBufferGetDesc
};

static HRESULT
Ps4D3d9ShaderQueryInterface(
    PS4_D3D9_RT_SHADER *Shader,
    REFIID Iid,
    void **Out)
{
    const GUID *Expected = Shader->Stage == PS4_GCN_STAGE_VS ?
        &IID_IDirect3DVertexShader9 : &IID_IDirect3DPixelShader9;
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) || IsEqualGUID(Iid, Expected))
    {
        InterlockedIncrement(&Shader->References);
        *Out = Shader;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG
Ps4D3d9ShaderAddRef(PS4_D3D9_RT_SHADER *Shader)
{
    return InterlockedIncrement(&Shader->References);
}

static ULONG
Ps4D3d9ShaderRelease(PS4_D3D9_RT_SHADER *Shader)
{
    ULONG References = InterlockedDecrement(&Shader->References);
    PS4_D3D9_RUNTIME_DEVICE *Device = Shader->Device;

    if (References == 1 && Shader->OwnsDeviceReference &&
        ((Shader->Stage == PS4_GCN_STAGE_VS &&
          Device->VertexShader == Shader) ||
         (Shader->Stage == PS4_GCN_STAGE_PS &&
          Device->PixelShader == Shader)))
    {
        Shader->OwnsDeviceReference = FALSE;
        IDirect3DDevice9Ex_Release(
            &Device->IDirect3DDevice9Ex_iface);
        return References;
    }
    if (References == 0)
    {
        BOOL OwnsDeviceReference = Shader->OwnsDeviceReference;
        if (Device->VertexShader == Shader)
        {
            Device->VertexShader = NULL;
            (VOID)Device->Funcs.pfnSetVertexShaderFunc(
                Device->DriverDeviceHandle, NULL);
        }
        if (Device->PixelShader == Shader)
        {
            Device->PixelShader = NULL;
            (VOID)Device->Funcs.pfnSetPixelShader(
                Device->DriverDeviceHandle, NULL);
        }
        if (Shader->DriverShader != NULL)
        {
            if (Shader->Stage == PS4_GCN_STAGE_VS &&
                Device->Funcs.pfnDeleteVertexShaderFunc != NULL)
                (VOID)Device->Funcs.pfnDeleteVertexShaderFunc(
                    Device->DriverDeviceHandle,
                    (HANDLE)Shader->DriverShader);
            else if (Shader->Stage == PS4_GCN_STAGE_PS &&
                     Device->Funcs.pfnDeletePixelShader != NULL)
                (VOID)Device->Funcs.pfnDeletePixelShader(
                    Device->DriverDeviceHandle,
                    (HANDLE)Shader->DriverShader);
        }
        HeapFree(GetProcessHeap(), 0, Shader);
        if (OwnsDeviceReference)
            IDirect3DDevice9Ex_Release(
                &Device->IDirect3DDevice9Ex_iface);
    }
    return References;
}

static HRESULT
Ps4D3d9ShaderGetDevice(
    PS4_D3D9_RT_SHADER *Shader,
    IDirect3DDevice9 **Device)
{
    if (Device == NULL)
        return E_POINTER;
    *Device = (IDirect3DDevice9 *)&Shader->Device->IDirect3DDevice9Ex_iface;
    IDirect3DDevice9_AddRef(*Device);
    return S_OK;
}

static HRESULT
Ps4D3d9ShaderGetFunction(
    PS4_D3D9_RT_SHADER *Shader,
    void *Data,
    UINT *Size)
{
    UINT Bytes;
    if (Shader == NULL || Size == NULL ||
        Shader->DriverShader == NULL)
        return E_INVALIDARG;
    Bytes = Shader->DriverShader->TokenDwords * sizeof(UINT);
    if (Data == NULL)
    {
        *Size = Bytes;
        return S_OK;
    }
    if (*Size < Bytes)
    {
        *Size = Bytes;
        return D3DERR_MOREDATA;
    }
    CopyMemory(Data, Shader->DriverShader->Tokens, Bytes);
    *Size = Bytes;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9VertexShaderQueryInterface(
    IDirect3DVertexShader9 *Iface, REFIID Iid, void **Out)
{
    return Ps4D3d9ShaderQueryInterface(
        (PS4_D3D9_RT_SHADER *)Iface, Iid, Out);
}

static ULONG WINAPI
Ps4D3d9VertexShaderAddRef(IDirect3DVertexShader9 *Iface)
{
    return Ps4D3d9ShaderAddRef((PS4_D3D9_RT_SHADER *)Iface);
}

static ULONG WINAPI
Ps4D3d9VertexShaderRelease(IDirect3DVertexShader9 *Iface)
{
    return Ps4D3d9ShaderRelease((PS4_D3D9_RT_SHADER *)Iface);
}

static HRESULT WINAPI
Ps4D3d9VertexShaderGetDevice(
    IDirect3DVertexShader9 *Iface, IDirect3DDevice9 **Device)
{
    return Ps4D3d9ShaderGetDevice(
        (PS4_D3D9_RT_SHADER *)Iface, Device);
}

static HRESULT WINAPI
Ps4D3d9VertexShaderGetFunction(
    IDirect3DVertexShader9 *Iface, void *Data, UINT *Size)
{
    return Ps4D3d9ShaderGetFunction(
        (PS4_D3D9_RT_SHADER *)Iface, Data, Size);
}

static HRESULT WINAPI
Ps4D3d9PixelShaderQueryInterface(
    IDirect3DPixelShader9 *Iface, REFIID Iid, void **Out)
{
    return Ps4D3d9ShaderQueryInterface(
        (PS4_D3D9_RT_SHADER *)Iface, Iid, Out);
}

static ULONG WINAPI
Ps4D3d9PixelShaderAddRef(IDirect3DPixelShader9 *Iface)
{
    return Ps4D3d9ShaderAddRef((PS4_D3D9_RT_SHADER *)Iface);
}

static ULONG WINAPI
Ps4D3d9PixelShaderRelease(IDirect3DPixelShader9 *Iface)
{
    return Ps4D3d9ShaderRelease((PS4_D3D9_RT_SHADER *)Iface);
}

static HRESULT WINAPI
Ps4D3d9PixelShaderGetDevice(
    IDirect3DPixelShader9 *Iface, IDirect3DDevice9 **Device)
{
    return Ps4D3d9ShaderGetDevice(
        (PS4_D3D9_RT_SHADER *)Iface, Device);
}

static HRESULT WINAPI
Ps4D3d9PixelShaderGetFunction(
    IDirect3DPixelShader9 *Iface, void *Data, UINT *Size)
{
    return Ps4D3d9ShaderGetFunction(
        (PS4_D3D9_RT_SHADER *)Iface, Data, Size);
}

static struct IDirect3DVertexShader9Vtbl Ps4D3d9VertexShaderVtbl =
{
    Ps4D3d9VertexShaderQueryInterface,
    Ps4D3d9VertexShaderAddRef,
    Ps4D3d9VertexShaderRelease,
    Ps4D3d9VertexShaderGetDevice,
    Ps4D3d9VertexShaderGetFunction
};

static struct IDirect3DPixelShader9Vtbl Ps4D3d9PixelShaderVtbl =
{
    Ps4D3d9PixelShaderQueryInterface,
    Ps4D3d9PixelShaderAddRef,
    Ps4D3d9PixelShaderRelease,
    Ps4D3d9PixelShaderGetDevice,
    Ps4D3d9PixelShaderGetFunction
};

static ULONG WINAPI
Ps4D3d9DeclarationAddRef(IDirect3DVertexDeclaration9 *Iface);

static HRESULT WINAPI
Ps4D3d9DeclarationQueryInterface(
    IDirect3DVertexDeclaration9 *Iface, REFIID Iid, void **Out)
{
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3DVertexDeclaration9))
    {
        PS4_D3D9_RT_DECLARATION *Declaration =
            CONTAINING_RECORD(Iface, PS4_D3D9_RT_DECLARATION, iface);
        Ps4D3d9DeclarationAddRef(Iface);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4D3d9DeclarationAddRef(IDirect3DVertexDeclaration9 *Iface)
{
    PS4_D3D9_RT_DECLARATION *Declaration =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_DECLARATION, iface);
    PS4_D3D9_RUNTIME_DEVICE *Device = Declaration->Device;
    ULONG References;

    EnterCriticalSection(&Device->TeardownLock);
    References = InterlockedIncrement(&Declaration->References);
    if (Declaration->Bound &&
        InterlockedCompareExchange(
            &Declaration->OwnsDeviceReference, 1, 0) == 0)
        IDirect3DDevice9Ex_AddRef(
            &Device->IDirect3DDevice9Ex_iface);
    LeaveCriticalSection(&Device->TeardownLock);
    return References;
}

static ULONG
Ps4D3d9DeclarationBindAddRef(
    PS4_D3D9_RT_DECLARATION *Declaration)
{
    Declaration->Bound = TRUE;
    return InterlockedIncrement(&Declaration->References);
}

static ULONG WINAPI
Ps4D3d9DeclarationRelease(IDirect3DVertexDeclaration9 *Iface)
{
    PS4_D3D9_RT_DECLARATION *Declaration =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_DECLARATION, iface);
    PS4_D3D9_RUNTIME_DEVICE *Device = Declaration->Device;
    ULONG References;
    BOOL ReleaseDevice = FALSE;

    EnterCriticalSection(&Device->TeardownLock);
    References = InterlockedDecrement(&Declaration->References);
    if (References == 1 && Declaration->Bound &&
        InterlockedCompareExchange(
            &Declaration->OwnsDeviceReference, 0, 1) != 0)
        ReleaseDevice = TRUE;
    if (References == 0)
    {
        if (Device->VertexDeclaration == Declaration)
            Device->VertexDeclaration = NULL;
        if (InterlockedCompareExchange(
                &Declaration->OwnsDeviceReference, 0, 1) != 0)
            ReleaseDevice = TRUE;
        HeapFree(GetProcessHeap(), 0, Declaration);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    if (ReleaseDevice)
        IDirect3DDevice9Ex_Release(&Device->IDirect3DDevice9Ex_iface);
    return References;
}

static ULONG
Ps4D3d9DeclarationBindRelease(
    PS4_D3D9_RT_DECLARATION *Declaration)
{
    Declaration->Bound = FALSE;
    return Ps4D3d9DeclarationRelease(&Declaration->iface);
}

static HRESULT WINAPI
Ps4D3d9DeclarationGetDevice(
    IDirect3DVertexDeclaration9 *Iface, IDirect3DDevice9 **Device)
{
    PS4_D3D9_RT_DECLARATION *Declaration =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_DECLARATION, iface);
    if (Device == NULL)
        return E_POINTER;
    *Device = (IDirect3DDevice9 *)&Declaration->Device->IDirect3DDevice9Ex_iface;
    IDirect3DDevice9_AddRef(*Device);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeclarationGetDeclaration(
    IDirect3DVertexDeclaration9 *Iface,
    D3DVERTEXELEMENT9 *Elements,
    UINT *Count)
{
    PS4_D3D9_RT_DECLARATION *Declaration =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_DECLARATION, iface);
    if (Count == NULL)
        return E_POINTER;
    if (Elements != NULL)
    {
        if (*Count < Declaration->Count)
        {
            *Count = Declaration->Count;
            return D3DERR_MOREDATA;
        }
        CopyMemory(Elements, Declaration->Elements,
                   Declaration->Count * sizeof(Declaration->Elements[0]));
    }
    *Count = Declaration->Count;
    return S_OK;
}

static struct IDirect3DVertexDeclaration9Vtbl Ps4D3d9DeclarationVtbl =
{
    Ps4D3d9DeclarationQueryInterface,
    Ps4D3d9DeclarationAddRef,
    Ps4D3d9DeclarationRelease,
    Ps4D3d9DeclarationGetDevice,
    Ps4D3d9DeclarationGetDeclaration
};

static D3DDDIQUERYTYPE
Ps4D3d9QueryType(D3DQUERYTYPE Type)
{
    switch (Type)
    {
        case D3DQUERYTYPE_EVENT: return D3DDDIQUERYTYPE_EVENT;
        case D3DQUERYTYPE_OCCLUSION: return (D3DDDIQUERYTYPE)0;
        case D3DQUERYTYPE_TIMESTAMP: return D3DDDIQUERYTYPE_TIMESTAMP;
        case D3DQUERYTYPE_TIMESTAMPDISJOINT: return D3DDDIQUERYTYPE_TIMESTAMPDISJOINT;
        case D3DQUERYTYPE_TIMESTAMPFREQ: return D3DDDIQUERYTYPE_TIMESTAMPFREQ;
        default: return (D3DDDIQUERYTYPE)0;
    }
}

static DWORD
Ps4D3d9QueryDataSize(D3DQUERYTYPE Type)
{
    switch (Type)
    {
        case D3DQUERYTYPE_EVENT:
            return sizeof(BOOL);
        case D3DQUERYTYPE_OCCLUSION:
            return sizeof(DWORD);
        case D3DQUERYTYPE_TIMESTAMP:
            return sizeof(UINT64);
        case D3DQUERYTYPE_TIMESTAMPDISJOINT:
            return sizeof(BOOL);
        case D3DQUERYTYPE_TIMESTAMPFREQ:
            return sizeof(UINT64);
        default:
            return 0;
    }
}

static HRESULT WINAPI
Ps4D3d9QueryQueryInterface(IDirect3DQuery9 *Iface, REFIID Iid, void **Out)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3DQuery9))
    {
        InterlockedIncrement(&Query->References);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4D3d9QueryAddRef(IDirect3DQuery9 *Iface)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    return InterlockedIncrement(&Query->References);
}

static ULONG WINAPI
Ps4D3d9QueryRelease(IDirect3DQuery9 *Iface)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    ULONG References = InterlockedDecrement(&Query->References);
    if (References == 0)
    {
        PS4_D3D9_RUNTIME_DEVICE *Device = Query->Device;
        (VOID)Device->Funcs.pfnDestroyQuery(
            Device->DriverDeviceHandle, Query->hDriverQuery);
        HeapFree(GetProcessHeap(), 0, Query);
        IDirect3DDevice9Ex_Release(&Device->IDirect3DDevice9Ex_iface);
    }
    return References;
}

static HRESULT WINAPI
Ps4D3d9QueryGetDevice(IDirect3DQuery9 *Iface, IDirect3DDevice9 **Device)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    if (Device == NULL)
        return E_POINTER;
    *Device = (IDirect3DDevice9 *)&Query->Device->IDirect3DDevice9Ex_iface;
    IDirect3DDevice9_AddRef(*Device);
    return S_OK;
}

static D3DQUERYTYPE WINAPI
Ps4D3d9QueryGetType(IDirect3DQuery9 *Iface)
{
    return CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface)->Type;
}

static DWORD WINAPI
Ps4D3d9QueryGetDataSize(IDirect3DQuery9 *Iface)
{
    return Ps4D3d9QueryDataSize(
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface)->Type);
}

static HRESULT WINAPI
Ps4D3d9QueryIssue(IDirect3DQuery9 *Iface, DWORD Flags)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    D3DDDIARG_ISSUEQUERY Args;
    if (Query->Device->Funcs.pfnIssueQuery == NULL)
        return E_NOTIMPL;
    ZeroMemory(&Args, sizeof(Args));
    Args.hQuery = Query->hDriverQuery;
    Args.Flags.Begin = (Flags & D3DISSUE_BEGIN) != 0;
    Args.Flags.End = (Flags & D3DISSUE_END) != 0;
    return Query->Device->Funcs.pfnIssueQuery(
        Query->Device->DriverDeviceHandle, &Args);
}

static HRESULT WINAPI
Ps4D3d9QueryGetData(
    IDirect3DQuery9 *Iface, void *Data, DWORD Size, DWORD Flags)
{
    PS4_D3D9_RT_QUERY *Query =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_QUERY, iface);
    D3DDDIARG_GETQUERYDATA Args;
    if (Query->Device->Funcs.pfnGetQueryData == NULL)
        return E_NOTIMPL;
    if ((Flags & D3DGETDATA_FLUSH) != 0)
        (VOID)Ps4D3d9Flush(Query->Device->DriverDevice);
    if (Data != NULL && Size < Ps4D3d9QueryDataSize(Query->Type))
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Args, sizeof(Args));
    Args.hQuery = Query->hDriverQuery;
    Args.pData = Data;
    return Query->Device->Funcs.pfnGetQueryData(
        Query->Device->DriverDeviceHandle, &Args);
}

static struct IDirect3DQuery9Vtbl Ps4D3d9QueryVtbl =
{
    Ps4D3d9QueryQueryInterface,
    Ps4D3d9QueryAddRef,
    Ps4D3d9QueryRelease,
    Ps4D3d9QueryGetDevice,
    Ps4D3d9QueryGetType,
    Ps4D3d9QueryGetDataSize,
    Ps4D3d9QueryIssue,
    Ps4D3d9QueryGetData
};

static HRESULT WINAPI
Ps4D3d9SwapChainQueryInterface(
    IDirect3DSwapChain9Ex *Iface, REFIID Iid, void **Out)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3DSwapChain9) ||
        (SwapChain->Device->Runtime->Extended &&
         IsEqualGUID(Iid, &IID_IDirect3DSwapChain9Ex)))
    {
        InterlockedIncrement(&SwapChain->References);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4D3d9SwapChainAddRef(IDirect3DSwapChain9Ex *Iface)
{
    return InterlockedIncrement(
        &CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface)->References);
}

static ULONG WINAPI
Ps4D3d9SwapChainRelease(IDirect3DSwapChain9Ex *Iface)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    ULONG References = InterlockedDecrement(&SwapChain->References);
    if (References == 0)
    {
        PS4_D3D9_RUNTIME_DEVICE *Device = SwapChain->Device;
        BOOL ParentOwned = SwapChain->ParentOwned;
        if (SwapChain->BackBuffer != NULL)
            Ps4D3d9ResourceRelease(SwapChain->BackBuffer);
        HeapFree(GetProcessHeap(), 0, SwapChain);
        if (!ParentOwned)
            IDirect3DDevice9Ex_Release(&Device->IDirect3DDevice9Ex_iface);
    }
    return References;
}

static HRESULT WINAPI
Ps4D3d9SwapChainPresent(
    IDirect3DSwapChain9Ex *Iface,
    const RECT *Source,
    const RECT *Destination,
    HWND Window,
    const RGNDATA *Dirty,
    DWORD Flags)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    D3DDDIARG_PRESENT Args;

    (VOID)Source;
    (VOID)Destination;
    (VOID)Window;
    (VOID)Dirty;
    if (SwapChain->Device->Lost)
        return D3DERR_DEVICELOST;
    if (SwapChain->BackBuffer == NULL ||
        SwapChain->Device->Funcs.pfnPresent == NULL)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Args, sizeof(Args));
    Args.hSrcResource = SwapChain->BackBuffer->hDriverResource;
    Args.SrcSubResourceIndex = 0;
    Args.Flags.Flip = 1;
    Args.Flags.Blt = 1;
    Args.Flags.AllowTearing = (Flags & D3DPRESENT_DONOTWAIT) != 0;
    Args.FlipInterval =
        SwapChain->Parameters.PresentationInterval == D3DPRESENT_INTERVAL_ONE ?
        D3DDDI_FLIPINTERVAL_ONE : D3DDDI_FLIPINTERVAL_IMMEDIATE;
    if (FAILED(SwapChain->Device->Funcs.pfnPresent(
            SwapChain->Device->DriverDeviceHandle, &Args)))
        return D3DERR_DEVICELOST;
    ++SwapChain->PresentCount;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetFrontBufferData(
    IDirect3DSwapChain9Ex *Iface, IDirect3DSurface9 *Destination)
{
    (VOID)Iface;
    (VOID)Destination;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetBackBuffer(
    IDirect3DSwapChain9Ex *Iface,
    UINT Index,
    D3DBACKBUFFER_TYPE Type,
    IDirect3DSurface9 **BackBuffer)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (BackBuffer == NULL)
        return E_POINTER;
    *BackBuffer = NULL;
    if (Index != 0 || Type != D3DBACKBUFFER_TYPE_MONO ||
        SwapChain->BackBuffer == NULL)
        return D3DERR_INVALIDCALL;
    Ps4D3d9ResourceAddRef(SwapChain->BackBuffer);
    *BackBuffer = (IDirect3DSurface9 *)SwapChain->BackBuffer;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetRasterStatus(
    IDirect3DSwapChain9Ex *Iface, D3DRASTER_STATUS *Status)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (Status == NULL)
        return E_POINTER;
    ZeroMemory(Status, sizeof(*Status));
    Status->InVBlank = FALSE;
    Status->ScanLine = 0;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetDisplayMode(
    IDirect3DSwapChain9Ex *Iface, D3DDISPLAYMODE *Mode)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    return Ps4D3d9GetDisplayMode(SwapChain->Device->Runtime, Mode);
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetDevice(
    IDirect3DSwapChain9Ex *Iface, IDirect3DDevice9 **Device)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (Device == NULL)
        return E_POINTER;
    *Device = (IDirect3DDevice9 *)&SwapChain->Device->IDirect3DDevice9Ex_iface;
    IDirect3DDevice9_AddRef(*Device);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetPresentParameters(
    IDirect3DSwapChain9Ex *Iface, D3DPRESENT_PARAMETERS *Parameters)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (Parameters == NULL)
        return E_POINTER;
    *Parameters = SwapChain->Parameters;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetLastPresentCount(
    IDirect3DSwapChain9Ex *Iface, UINT *PresentCount)
{
    if (PresentCount == NULL)
        return E_POINTER;
    *PresentCount =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface)->PresentCount;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetPresentStats(
    IDirect3DSwapChain9Ex *Iface, D3DPRESENTSTATS *Stats)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    if (Stats == NULL)
        return E_POINTER;
    ZeroMemory(Stats, sizeof(*Stats));
    Stats->PresentCount = SwapChain->PresentCount;
    Stats->PresentRefreshCount = SwapChain->PresentCount;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9SwapChainGetDisplayModeEx(
    IDirect3DSwapChain9Ex *Iface,
    D3DDISPLAYMODEEX *Mode,
    D3DDISPLAYROTATION *Rotation)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain =
        CONTAINING_RECORD(Iface, PS4_D3D9_RT_SWAPCHAIN, iface);
    D3DDISPLAYMODE Display;
    HRESULT Hr = Ps4D3d9GetDisplayMode(
        SwapChain->Device->Runtime, &Display);
    if (FAILED(Hr))
        return Hr;
    if (Mode == NULL || Mode->Size != sizeof(*Mode))
        return D3DERR_INVALIDCALL;
    Mode->Width = Display.Width;
    Mode->Height = Display.Height;
    Mode->RefreshRate = Display.RefreshRate;
    Mode->Format = Display.Format;
    Mode->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    if (Rotation != NULL)
        *Rotation = D3DDISPLAYROTATION_IDENTITY;
    return S_OK;
}

static struct IDirect3DSwapChain9ExVtbl Ps4D3d9SwapChainVtbl =
{
    Ps4D3d9SwapChainQueryInterface,
    Ps4D3d9SwapChainAddRef,
    Ps4D3d9SwapChainRelease,
    Ps4D3d9SwapChainPresent,
    Ps4D3d9SwapChainGetFrontBufferData,
    Ps4D3d9SwapChainGetBackBuffer,
    Ps4D3d9SwapChainGetRasterStatus,
    Ps4D3d9SwapChainGetDisplayMode,
    Ps4D3d9SwapChainGetDevice,
    Ps4D3d9SwapChainGetPresentParameters,
    Ps4D3d9SwapChainGetLastPresentCount,
    Ps4D3d9SwapChainGetPresentStats,
    Ps4D3d9SwapChainGetDisplayModeEx
};

static HRESULT
Ps4D3d9CreateSwapChain(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    D3DPRESENT_PARAMETERS *Parameters,
    BOOL ParentOwned,
    PS4_D3D9_RT_SWAPCHAIN **Out)
{
    PS4_D3D9_RT_SWAPCHAIN *SwapChain;
    UINT Width, Height;
    HRESULT Hr;

    if (Out != NULL)
        *Out = NULL;
    if (Device == NULL || Parameters == NULL || Out == NULL)
        return E_INVALIDARG;
    SwapChain = (PS4_D3D9_RT_SWAPCHAIN *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*SwapChain));
    if (SwapChain == NULL)
        return E_OUTOFMEMORY;
    SwapChain->iface.lpVtbl = &Ps4D3d9SwapChainVtbl;
    SwapChain->References = 1;
    SwapChain->Device = Device;
    SwapChain->Parameters = *Parameters;
    SwapChain->ParentOwned = ParentOwned;
    SwapChain->MaxFrameLatency = Device->MaxFrameLatency;
    if (Parameters->hDeviceWindow != NULL && Parameters->BackBufferWidth == 0)
    {
        RECT Rect;
        if (GetClientRect(Parameters->hDeviceWindow, &Rect))
        {
            Width = max((UINT)(Rect.right - Rect.left), 1u);
            Height = max((UINT)(Rect.bottom - Rect.top), 1u);
        }
        else
        {
            Width = 1;
            Height = 1;
        }
    }
    else
    {
        D3DDISPLAYMODE Mode;
        Hr = Ps4D3d9GetDisplayMode(Device->Runtime, &Mode);
        if (FAILED(Hr))
        {
            HeapFree(GetProcessHeap(), 0, SwapChain);
            return Hr;
        }
        Width = Parameters->BackBufferWidth ?
            Parameters->BackBufferWidth : Mode.Width;
        Height = Parameters->BackBufferHeight ?
            Parameters->BackBufferHeight : Mode.Height;
    }
    if (Width > PS4D3D9_MAX_RENDER_DIMENSION ||
        Height > PS4D3D9_MAX_RENDER_DIMENSION)
    {
        HeapFree(GetProcessHeap(), 0, SwapChain);
        return D3DERR_INVALIDCALL;
    }
    SwapChain->Parameters.BackBufferWidth = Width;
    SwapChain->Parameters.BackBufferHeight = Height;
    SwapChain->Parameters.BackBufferFormat =
        Parameters->BackBufferFormat == D3DFMT_UNKNOWN ?
            D3DFMT_X8R8G8B8 : Parameters->BackBufferFormat;
    Hr = Ps4D3d9CreateRuntimeResource(
        Device, PS4_RT_RESOURCE_SURFACE, D3DRTYPE_SURFACE,
        Width, Height, 1, 1, D3DUSAGE_RENDERTARGET,
        SwapChain->Parameters.BackBufferFormat, D3DPOOL_DEFAULT,
        0, NULL, ParentOwned, &SwapChain->BackBuffer);
    if (FAILED(Hr))
    {
        HeapFree(GetProcessHeap(), 0, SwapChain);
        return Hr;
    }
    if (ParentOwned)
    {
        SwapChain->BackBuffer->ParentOwned = TRUE;
        if (InterlockedExchange(
                &SwapChain->BackBuffer->OwnsDeviceReference, 0) != 0)
            InterlockedDecrement(&Device->References);
    }
    else
    {
        InterlockedIncrement(&Device->References);
    }
    *Out = SwapChain;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceQueryInterface(
    IDirect3DDevice9Ex *Iface, REFIID Iid, void **Out)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Out == NULL)
        return E_POINTER;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IDirect3DDevice9) ||
        (Device->Runtime->Extended &&
         IsEqualGUID(Iid, &IID_IDirect3DDevice9Ex)))
    {
        InterlockedIncrement(&Device->References);
        *Out = Iface;
        return S_OK;
    }
    *Out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Ps4D3d9DeviceAddRef(IDirect3DDevice9Ex *Iface)
{
    return InterlockedIncrement(
        &Ps4D3d9RuntimeDeviceFrom(Iface)->References);
}

static HRESULT
Ps4D3d9ReleaseRuntimeBoundResources(PS4_D3D9_RUNTIME_DEVICE *Device)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    UINT Index;
    HRESULT Hr;

    Resource = Device->RenderTarget;
    if (Resource != NULL)
    {
        D3DDDIARG_SETRENDERTARGET Args = {0};
        Hr = Device->Funcs.pfnSetRenderTarget(
            Device->DriverDeviceHandle, &Args);
        if (FAILED(Hr))
            return Hr;
        Device->RenderTarget = NULL;
        Ps4D3d9ResourceBindRelease(Resource);
    }

    Resource = Device->DepthStencil;
    if (Resource != NULL)
    {
        D3DDDIARG_SETDEPTHSTENCIL Args = {0};
        Hr = Device->Funcs.pfnSetDepthStencil(
            Device->DriverDeviceHandle, &Args);
        if (FAILED(Hr))
            return Hr;
        Device->DepthStencil = NULL;
        Ps4D3d9ResourceBindRelease(Resource);
    }

    for (Index = 0; Index < ARRAYSIZE(Device->Textures); ++Index)
    {
        Resource = Device->Textures[Index];
        if (Resource == NULL)
            continue;
        Hr = Device->Funcs.pfnSetTexture(
            Device->DriverDeviceHandle, Index, NULL);
        if (FAILED(Hr))
            return Hr;
        Device->Textures[Index] = NULL;
        Ps4D3d9ResourceBindRelease(Resource);
    }

    for (Index = 0; Index < ARRAYSIZE(Device->Streams); ++Index)
    {
        D3DDDIARG_SETSTREAMSOURCE Args = {0};
        Resource = Device->Streams[Index];
        if (Resource == NULL)
            continue;
        Args.Stream = Index;
        Hr = Device->Funcs.pfnSetStreamSource(
            Device->DriverDeviceHandle, &Args);
        if (FAILED(Hr))
            return Hr;
        Device->Streams[Index] = NULL;
        Ps4D3d9ResourceBindRelease(Resource);
    }

    Resource = Device->IndexBuffer;
    if (Resource != NULL)
    {
        D3DDDIARG_SETINDICES Args = {0};
        Args.Stride = 2;
        Hr = Device->Funcs.pfnSetIndices(
            Device->DriverDeviceHandle, &Args);
        if (FAILED(Hr))
            return Hr;
        Device->IndexBuffer = NULL;
        Ps4D3d9ResourceBindRelease(Resource);
    }

    if (Device->VertexDeclaration != NULL)
    {
        PS4_D3D9_RT_DECLARATION *Declaration =
            Device->VertexDeclaration;
        Device->VertexDeclaration = NULL;
        Ps4D3d9DeclarationBindRelease(Declaration);
    }
    return S_OK;
}

static HRESULT
Ps4D3d9ReleaseRuntimeBoundShaders(PS4_D3D9_RUNTIME_DEVICE *Device)
{
    PS4_D3D9_RT_SHADER *Shader;
    HRESULT Hr;

    Shader = Device->VertexShader;
    if (Shader != NULL)
    {
        if (Device->Funcs.pfnSetVertexShaderFunc == NULL)
            return E_NOTIMPL;
        Hr = Device->Funcs.pfnSetVertexShaderFunc(
            Device->DriverDeviceHandle, NULL);
        if (FAILED(Hr))
            return Hr;
        Device->VertexShader = NULL;
        Ps4D3d9ShaderRelease(Shader);
    }
    Shader = Device->PixelShader;
    if (Shader != NULL)
    {
        if (Device->Funcs.pfnSetPixelShader == NULL)
            return E_NOTIMPL;
        Hr = Device->Funcs.pfnSetPixelShader(
            Device->DriverDeviceHandle, NULL);
        if (FAILED(Hr))
            return Hr;
        Device->PixelShader = NULL;
        Ps4D3d9ShaderRelease(Shader);
    }
    return S_OK;
}

static HRESULT
Ps4D3d9FinalizeRuntimeDevice(PS4_D3D9_RUNTIME_DEVICE *Device)
{
    HRESULT Hr;
    NTSTATUS Status;
    PS4_D3D9_RUNTIME *Runtime;

    if (!Device->DriverDestroyCompleted)
    {
        if (Device->DriverDeviceHandle == NULL ||
            Device->Funcs.pfnDestroyDevice == NULL)
            return E_NOTIMPL;
        Hr = Device->Funcs.pfnDestroyDevice(
            Device->DriverDeviceHandle);
        if (FAILED(Hr))
        {
            if (Device->DriverDevice != NULL)
            {
                Device->DriverDevice->LastError = Hr;
                ++Device->DriverDevice->LastErrorGeneration;
            }
            return Hr;
        }
        Device->DriverDestroyCompleted = TRUE;
        Device->DriverDeviceHandle = NULL;
        Device->DriverDevice = NULL;
    }

    if (!Device->RuntimeCallbacksDestroyCompleted)
    {
        if (Device->hRuntimeDevice != NULL &&
            Device->DestroyCallbacks != NULL)
        {
            Hr = Device->DestroyCallbacks(Device->hRuntimeDevice);
            if (FAILED(Hr))
                return Hr;
        }
        Device->RuntimeCallbacksDestroyCompleted = TRUE;
        Device->hRuntimeDevice = NULL;
        if (Device->RuntimeModule != NULL)
        {
            FreeLibrary(Device->RuntimeModule);
            Device->RuntimeModule = NULL;
        }
    }

    if (!Device->KmDeviceDestroyCompleted && Device->hKmDevice != 0)
    {
        D3DKMT_DESTROYDEVICE Destroy = {Device->hKmDevice};
        Status = D3DKMTDestroyDevice(&Destroy);
        if (Status < 0)
            return Ps4D3d9StatusToHr(Status);
        Device->KmDeviceDestroyCompleted = TRUE;
        Device->hKmDevice = 0;
    }

    Runtime = Device->Runtime;
    Device->Runtime = NULL;
    if (Runtime != NULL)
    {
        InterlockedDecrement(&Runtime->DeviceCount);
        IDirect3D9Ex_Release(&Runtime->IDirect3D9Ex_iface);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    DeleteCriticalSection(&Device->TeardownLock);
    HeapFree(GetProcessHeap(), 0, Device);
    return S_OK;
}

static ULONG WINAPI
Ps4D3d9DeviceRelease(IDirect3DDevice9Ex *Iface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    ULONG References = InterlockedDecrement(&Device->References);

    if (References != 0)
        return References;

    EnterCriticalSection(&Device->TeardownLock);
    if (Device->TeardownInProgress)
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return 0;
    }
    Device->TeardownInProgress = TRUE;

    for (;;)
    {
        HRESULT Hr = Ps4D3d9ReleaseRuntimeBoundResources(Device);

        if (SUCCEEDED(Hr) && !Device->DriverDestroyCompleted &&
            Device->ImplicitSwapChain != NULL)
        {
            IDirect3DSwapChain9Ex_Release(Device->ImplicitSwapChain);
            Device->ImplicitSwapChain = NULL;
        }
        if (SUCCEEDED(Hr))
            Hr = Ps4D3d9ReleaseRuntimeBoundShaders(Device);

        if (SUCCEEDED(Hr))
            Hr = Ps4D3d9FinalizeRuntimeDevice(Device);
        if (SUCCEEDED(Hr))
            return 0;

        if (!Device->DriverDestroyCompleted &&
            Device->Funcs.pfnFlush != NULL)
            (VOID)Device->Funcs.pfnFlush(
                Device->DriverDeviceHandle);
        if (Device->DriverDevice != NULL)
        {
            Device->DriverDevice->LastError = Hr;
            ++Device->DriverDevice->LastErrorGeneration;
        }
        Sleep(1);
    }
}

static HRESULT WINAPI
Ps4D3d9DeviceTestCooperativeLevel(IDirect3DDevice9Ex *Iface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    return Device->Lost ? D3DERR_DEVICELOST : S_OK;
}

static UINT WINAPI
Ps4D3d9DeviceGetAvailableTextureMem(IDirect3DDevice9Ex *Iface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    ULONGLONG Bytes = Device->DriverDevice->GpuInfo.VramFreeBytes;
    if (Bytes > UINT_MAX)
        return UINT_MAX;
    return (UINT)Bytes;
}

static HRESULT WINAPI
Ps4D3d9DeviceEvictManagedResources(IDirect3DDevice9Ex *Iface)
{
    (VOID)Iface;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetDirect3D(
    IDirect3DDevice9Ex *Iface, IDirect3D9 **D3d9)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (D3d9 == NULL)
        return E_POINTER;
    *D3d9 = (IDirect3D9 *)&Device->Runtime->IDirect3D9Ex_iface;
    IDirect3D9_AddRef(*D3d9);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetCaps(IDirect3DDevice9Ex *Iface, D3DCAPS9 *Caps)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Caps == NULL)
        return E_POINTER;
    *Caps = Device->Runtime->Caps;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetDisplayMode(
    IDirect3DDevice9Ex *Iface,
    UINT SwapChain,
    D3DDISPLAYMODE *Mode)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain != 0)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9GetDisplayMode(Device->Runtime, Mode);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetCreationParameters(
    IDirect3DDevice9Ex *Iface,
    D3DDEVICE_CREATION_PARAMETERS *Parameters)
{
    if (Parameters == NULL)
        return E_POINTER;
    *Parameters = Ps4D3d9RuntimeDeviceFrom(Iface)->Creation;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateAdditionalSwapChain(
    IDirect3DDevice9Ex *Iface,
    D3DPRESENT_PARAMETERS *Parameters,
    IDirect3DSwapChain9 **SwapChain)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_SWAPCHAIN *Created;
    HRESULT Hr;
    if (SwapChain == NULL)
        return E_POINTER;
    *SwapChain = NULL;
    Hr = Ps4D3d9CreateSwapChain(
        Device, Parameters, FALSE, &Created);
    if (FAILED(Hr))
        return Hr;
    ++Device->SwapChainCount;
    *SwapChain = (IDirect3DSwapChain9 *)&Created->iface;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetSwapChain(
    IDirect3DDevice9Ex *Iface,
    UINT Index,
    IDirect3DSwapChain9 **SwapChain)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain == NULL)
        return E_POINTER;
    *SwapChain = NULL;
    if (Index != 0 || Device->ImplicitSwapChain == NULL)
        return D3DERR_INVALIDCALL;
    IDirect3DSwapChain9Ex_AddRef(Device->ImplicitSwapChain);
    *SwapChain = (IDirect3DSwapChain9 *)Device->ImplicitSwapChain;
    return S_OK;
}

static UINT WINAPI
Ps4D3d9DeviceGetNumberOfSwapChains(IDirect3DDevice9Ex *Iface)
{
    return Ps4D3d9RuntimeDeviceFrom(Iface)->SwapChainCount;
}

static HRESULT WINAPI
Ps4D3d9DeviceReset(
    IDirect3DDevice9Ex *Iface, D3DPRESENT_PARAMETERS *Parameters)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_SWAPCHAIN *Old = Device->ImplicitSwapChain != NULL ?
        CONTAINING_RECORD(
            Device->ImplicitSwapChain, PS4_D3D9_RT_SWAPCHAIN, iface) : NULL;
    PS4_D3D9_RT_SWAPCHAIN *New = NULL;
    D3DPRESENT_PARAMETERS OldParameters = Device->Present;
    HRESULT Hr;
    if (Parameters == NULL)
        return D3DERR_INVALIDCALL;
    Device->Present = *Parameters;
    Hr = Ps4D3d9CreateSwapChain(
        Device, Parameters, TRUE, &New);
    if (FAILED(Hr))
    {
        Device->Present = OldParameters;
        return Hr;
    }
    Hr = Ps4D3d9DeviceSetRenderTarget(
        Iface, 0, (IDirect3DSurface9 *)New->BackBuffer);
    if (FAILED(Hr))
    {
        Device->Present = OldParameters;
        IDirect3DSwapChain9Ex_Release(&New->iface);
        return Hr;
    }
    Device->ImplicitSwapChain = &New->iface;
    if (Old != NULL)
        IDirect3DSwapChain9Ex_Release(&Old->iface);
    Device->Present = New->Parameters;
    Device->Lost = FALSE;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DevicePresent(
    IDirect3DDevice9Ex *Iface,
    const RECT *Source,
    const RECT *Destination,
    HWND Window,
    const RGNDATA *Dirty)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Device->ImplicitSwapChain == NULL)
        return D3DERR_DEVICELOST;
    return Ps4D3d9SwapChainPresent(
        Device->ImplicitSwapChain, Source, Destination, Window, Dirty, 0);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetBackBuffer(
    IDirect3DDevice9Ex *Iface,
    UINT SwapChain,
    UINT BackBuffer,
    D3DBACKBUFFER_TYPE Type,
    IDirect3DSurface9 **Surface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain != 0 || Device->ImplicitSwapChain == NULL)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9SwapChainGetBackBuffer(
        Device->ImplicitSwapChain, BackBuffer, Type, Surface);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetRasterStatus(
    IDirect3DDevice9Ex *Iface,
    UINT SwapChain,
    D3DRASTER_STATUS *Status)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain != 0 || Device->ImplicitSwapChain == NULL)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9SwapChainGetRasterStatus(
        Device->ImplicitSwapChain, Status);
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateTexture(
    IDirect3DDevice9Ex *Iface,
    UINT Width,
    UINT Height,
    UINT Levels,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    IDirect3DTexture9 **Texture,
    HANDLE *SharedHandle)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    UINT BytesPerPixel;
    BOOL BlockCompressed;
    VOID *SystemMemory = NULL;
    HRESULT Hr;
    if (Texture == NULL)
        return E_POINTER;
    *Texture = NULL;
    if (SharedHandle != NULL && *SharedHandle != NULL)
    {
        if (Pool != D3DPOOL_SYSTEMMEM || Levels != 1 ||
            Ps4D3d9MapFormat(
                (D3DDDIFORMAT)Format,
                &BytesPerPixel, &BlockCompressed) ==
                PS4_3D_FMT_UNKNOWN ||
            BlockCompressed ||
            Width > UINT_MAX / BytesPerPixel)
            return D3DERR_INVALIDCALL;
        SystemMemory = (VOID *)(ULONG_PTR)*SharedHandle;
    }
    if (Levels == 0)
        Levels = 1;
    else if (Levels != 1)
        return D3DERR_NOTAVAILABLE;
    Hr = Ps4D3d9CreateRuntimeResource(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        PS4_RT_RESOURCE_TEXTURE, D3DRTYPE_TEXTURE,
        Width, Height, 1, Levels, Usage, Format, Pool,
        0, NULL, FALSE, &Resource);
    if (SUCCEEDED(Hr))
    {
        Resource->SystemMemory = SystemMemory;
        Resource->SystemMemoryPitch =
            Width * (SystemMemory != NULL ? BytesPerPixel : 0u);
        if (SystemMemory != NULL)
            Hr = Ps4D3d9UploadSystemMemory(Resource);
        if (FAILED(Hr))
        {
            Ps4D3d9ResourceRelease(Resource);
            return Hr;
        }
        *Texture = (IDirect3DTexture9 *)Resource;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateVertexBuffer(
    IDirect3DDevice9Ex *Iface,
    UINT Length,
    DWORD Usage,
    DWORD Fvf,
    D3DPOOL Pool,
    IDirect3DVertexBuffer9 **Buffer,
    HANDLE *SharedHandle)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    HRESULT Hr;
    if (Buffer == NULL)
        return E_POINTER;
    *Buffer = NULL;
    if (SharedHandle != NULL)
        return D3DERR_NOTAVAILABLE;
    Hr = Ps4D3d9CreateRuntimeResource(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        PS4_RT_RESOURCE_VERTEX_BUFFER, D3DRTYPE_VERTEXBUFFER,
        Length, 1, 1, 1, Usage, D3DFMT_VERTEXDATA, Pool,
        Fvf, NULL, FALSE, &Resource);
    if (SUCCEEDED(Hr))
        *Buffer = (IDirect3DVertexBuffer9 *)Resource;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateIndexBuffer(
    IDirect3DDevice9Ex *Iface,
    UINT Length,
    DWORD Usage,
    D3DFORMAT Format,
    D3DPOOL Pool,
    IDirect3DIndexBuffer9 **Buffer,
    HANDLE *SharedHandle)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    HRESULT Hr;
    if (Buffer == NULL)
        return E_POINTER;
    *Buffer = NULL;
    if (SharedHandle != NULL)
        return D3DERR_NOTAVAILABLE;
    if (Format != D3DFMT_INDEX16 && Format != D3DFMT_INDEX32)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9CreateRuntimeResource(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        PS4_RT_RESOURCE_INDEX_BUFFER, D3DRTYPE_INDEXBUFFER,
        Length, 1, 1, 1, Usage, Format, Pool,
        0, NULL, FALSE, &Resource);
    if (SUCCEEDED(Hr))
        *Buffer = (IDirect3DIndexBuffer9 *)Resource;
    return Hr;
}

static HRESULT
Ps4D3d9DeviceCreateSurface(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    UINT Width,
    UINT Height,
    D3DFORMAT Format,
    DWORD Usage,
    D3DPOOL Pool,
    IDirect3DSurface9 **Surface)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    HRESULT Hr;
    Hr = Ps4D3d9CreateRuntimeResource(
        Device, PS4_RT_RESOURCE_SURFACE, D3DRTYPE_SURFACE,
        Width, Height, 1, 1, Usage, Format, Pool,
        0, NULL, FALSE, &Resource);
    if (SUCCEEDED(Hr))
        *Surface = (IDirect3DSurface9 *)Resource;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateRenderTarget(
    IDirect3DDevice9Ex *Iface,
    UINT Width,
    UINT Height,
    D3DFORMAT Format,
    D3DMULTISAMPLE_TYPE MultiSample,
    DWORD MultiSampleQuality,
    BOOL Lockable,
    IDirect3DSurface9 **Surface,
    HANDLE *SharedHandle)
{
    (VOID)Lockable;
    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    if (SharedHandle != NULL)
        return D3DERR_NOTAVAILABLE;
    if (MultiSample != D3DMULTISAMPLE_NONE || MultiSampleQuality != 0)
        return D3DERR_NOTAVAILABLE;
    return Ps4D3d9DeviceCreateSurface(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        Width, Height, Format, D3DUSAGE_RENDERTARGET,
        D3DPOOL_DEFAULT, Surface);
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateDepthStencilSurface(
    IDirect3DDevice9Ex *Iface,
    UINT Width,
    UINT Height,
    D3DFORMAT Format,
    D3DMULTISAMPLE_TYPE MultiSample,
    DWORD MultiSampleQuality,
    BOOL Discard,
    IDirect3DSurface9 **Surface,
    HANDLE *SharedHandle)
{
    (VOID)Discard;
    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    if (SharedHandle != NULL)
        return D3DERR_NOTAVAILABLE;
    if (MultiSample != D3DMULTISAMPLE_NONE || MultiSampleQuality != 0)
        return D3DERR_NOTAVAILABLE;
    return Ps4D3d9DeviceCreateSurface(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        Width, Height, Format, D3DUSAGE_DEPTHSTENCIL,
        D3DPOOL_DEFAULT, Surface);
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateOffscreenPlainSurface(
    IDirect3DDevice9Ex *Iface,
    UINT Width,
    UINT Height,
    D3DFORMAT Format,
    D3DPOOL Pool,
    IDirect3DSurface9 **Surface,
    HANDLE *SharedHandle)
{
    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    HRESULT Hr = Ps4D3d9DeviceCreateSurface(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        Width, Height, Format, 0, Pool, Surface);
    if (SUCCEEDED(Hr) && SharedHandle != NULL && *SharedHandle != NULL)
    {
        Hr = Ps4D3d9BindSystemMemory(
            (PS4_D3D9_RT_RESOURCE *)*Surface, *SharedHandle);
        if (FAILED(Hr))
        {
            IDirect3DSurface9_Release(*Surface);
            *Surface = NULL;
        }
    }
    return Hr;
}

static HRESULT
Ps4D3d9DeviceCopySurface(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    PS4_D3D9_RT_RESOURCE *Source,
    const RECT *SourceRect,
    PS4_D3D9_RT_RESOURCE *Destination,
    const RECT *DestinationRect,
    BOOL LinearFilter)
{
    D3DDDIARG_BLT Blt;
    if (Device->Funcs.pfnBlt == NULL ||
        Source == NULL || Destination == NULL)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Blt, sizeof(Blt));
    Blt.hSrcResource = Source->hDriverResource;
    Blt.SrcSubResourceIndex = Source->Subresource;
    Blt.hDstResource = Destination->hDriverResource;
    Blt.DstSubResourceIndex = Destination->Subresource;
    Blt.SrcRect.left = SourceRect ? SourceRect->left : 0;
    Blt.SrcRect.top = SourceRect ? SourceRect->top : 0;
    Blt.SrcRect.right = SourceRect ? SourceRect->right : (LONG)Source->Width;
    Blt.SrcRect.bottom = SourceRect ? SourceRect->bottom : (LONG)Source->Height;
    Blt.DstRect.left = DestinationRect ? DestinationRect->left : 0;
    Blt.DstRect.top = DestinationRect ? DestinationRect->top : 0;
    Blt.DstRect.right = DestinationRect ? DestinationRect->right : (LONG)Destination->Width;
    Blt.DstRect.bottom = DestinationRect ? DestinationRect->bottom : (LONG)Destination->Height;
    Blt.Flags.Linear = LinearFilter;
    return Device->Funcs.pfnBlt(Device->DriverDeviceHandle, &Blt);
}

static HRESULT WINAPI
Ps4D3d9DeviceUpdateSurface(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *SourceSurface,
    const RECT *SourceRect,
    IDirect3DSurface9 *DestinationSurface,
    const POINT *DestinationPoint)
{
    RECT Destination = {0};
    PS4_D3D9_RT_RESOURCE *Source =
        (PS4_D3D9_RT_RESOURCE *)SourceSurface;
    PS4_D3D9_RT_RESOURCE *Target =
        (PS4_D3D9_RT_RESOURCE *)DestinationSurface;
    if (Source == NULL || Target == NULL)
        return D3DERR_INVALIDCALL;
    if (DestinationPoint != NULL)
    {
        Destination.left = DestinationPoint->x;
        Destination.top = DestinationPoint->y;
        Destination.right = Destination.left +
            (SourceRect ? SourceRect->right - SourceRect->left : (LONG)Source->Width);
        Destination.bottom = Destination.top +
            (SourceRect ? SourceRect->bottom - SourceRect->top : (LONG)Source->Height);
    }
    return Ps4D3d9DeviceCopySurface(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        Source, SourceRect, Target,
        DestinationPoint ? &Destination : NULL, FALSE);
}

static HRESULT WINAPI
Ps4D3d9DeviceUpdateTexture(
    IDirect3DDevice9Ex *Iface,
    IDirect3DBaseTexture9 *Source,
    IDirect3DBaseTexture9 *Destination)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Src = (PS4_D3D9_RT_RESOURCE *)Source;
    PS4_D3D9_RT_RESOURCE *Dst = (PS4_D3D9_RT_RESOURCE *)Destination;
    HRESULT Hr = S_OK;
    UINT Level;

    if (Src == NULL || Dst == NULL ||
        Src->Kind != PS4_RT_RESOURCE_TEXTURE ||
        Dst->Kind != PS4_RT_RESOURCE_TEXTURE ||
        Src->SubresourceCount != Dst->SubresourceCount)
        return D3DERR_INVALIDCALL;
    for (Level = 0; Level < Src->SubresourceCount; ++Level)
    {
        PS4_D3D9_RT_RESOURCE SrcView = *Src;
        PS4_D3D9_RT_RESOURCE DstView = *Dst;
        SrcView.Subresource = Level;
        DstView.Subresource = Level;
        Hr = Ps4D3d9DeviceCopySurface(
            Device, &SrcView, NULL, &DstView, NULL, FALSE);
        if (FAILED(Hr))
            break;
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetRenderTargetData(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *RenderTarget,
    IDirect3DSurface9 *Destination)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Source =
        (PS4_D3D9_RT_RESOURCE *)RenderTarget;
    PS4_D3D9_RT_RESOURCE *Target =
        (PS4_D3D9_RT_RESOURCE *)Destination;
    HRESULT Hr;

    if (Source == NULL || Target == NULL ||
        Source->Device != Device || Target->Device != Device ||
        Source->Kind != PS4_RT_RESOURCE_SURFACE ||
        Target->Kind != PS4_RT_RESOURCE_SURFACE ||
        (Source->Usage & D3DUSAGE_RENDERTARGET) == 0 ||
        Target->Pool != D3DPOOL_SYSTEMMEM ||
        Source->Width != Target->Width ||
        Source->Height != Target->Height ||
        Source->Format != Target->Format)
        return D3DERR_INVALIDCALL;
    Hr = Ps4D3d9DeviceCopySurface(
        Device, Source, NULL, Target, NULL, FALSE);
    if (FAILED(Hr))
        return Hr;
    return Ps4D3d9Flush(Device->DriverDevice);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetFrontBufferData(
    IDirect3DDevice9Ex *Iface,
    UINT SwapChain,
    IDirect3DSurface9 *Destination)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain != 0 || Destination == NULL ||
        Device->ImplicitSwapChain == NULL)
        return D3DERR_INVALIDCALL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceStretchRect(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *Source,
    const RECT *SourceRect,
    IDirect3DSurface9 *Destination,
    const RECT *DestinationRect,
    D3DTEXTUREFILTERTYPE Filter)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Src =
        (PS4_D3D9_RT_RESOURCE *)Source;
    PS4_D3D9_RT_RESOURCE *Dst =
        (PS4_D3D9_RT_RESOURCE *)Destination;
    BOOL SrcDepth, DstDepth;

    if (Filter != D3DTEXF_NONE && Filter != D3DTEXF_POINT &&
        Filter != D3DTEXF_LINEAR)
        return D3DERR_INVALIDCALL;
    if (Src == NULL || Dst == NULL ||
        Src->Device != Device || Dst->Device != Device ||
        Src->Format != Dst->Format)
        return D3DERR_INVALIDCALL;
    SrcDepth = (Src->Usage & D3DUSAGE_DEPTHSTENCIL) != 0;
    DstDepth = (Dst->Usage & D3DUSAGE_DEPTHSTENCIL) != 0;
    if (SrcDepth || DstDepth)
    {
        if (!SrcDepth || !DstDepth || Filter != D3DTEXF_NONE ||
            (SourceRect != NULL &&
             (SourceRect->left != 0 || SourceRect->top != 0 ||
              SourceRect->right != (LONG)Src->Width ||
              SourceRect->bottom != (LONG)Src->Height)) ||
            (DestinationRect != NULL &&
             (DestinationRect->left != 0 ||
              DestinationRect->top != 0 ||
              DestinationRect->right != (LONG)Dst->Width ||
              DestinationRect->bottom != (LONG)Dst->Height)))
            return D3DERR_INVALIDCALL;
    }
    else if ((Src->Usage & D3DUSAGE_RENDERTARGET) == 0 ||
             ((Dst->Usage & D3DUSAGE_RENDERTARGET) == 0 &&
              Dst->Pool != D3DPOOL_SYSTEMMEM))
    {
        return D3DERR_INVALIDCALL;
    }
    return Ps4D3d9DeviceCopySurface(
        Device, Src, SourceRect, Dst, DestinationRect,
        Filter == D3DTEXF_LINEAR);
}

static HRESULT WINAPI
Ps4D3d9DeviceSetRenderTarget(
    IDirect3DDevice9Ex *Iface,
    DWORD Index,
    IDirect3DSurface9 *Surface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Surface;
    D3DDDIARG_SETRENDERTARGET Args;

    if (Index != 0 || Surface == NULL ||
        (Resource->Usage & D3DUSAGE_RENDERTARGET) == 0 ||
        Device->Funcs.pfnSetRenderTarget == NULL)
        return D3DERR_INVALIDCALL;
    EnterCriticalSection(&Device->TeardownLock);
    ZeroMemory(&Args, sizeof(Args));
    Args.RenderTargetIndex = Index;
    Args.hRenderTarget = Resource->hDriverResource;
    Args.SubResourceIndex = Resource->Subresource;
    if (FAILED(Device->Funcs.pfnSetRenderTarget(
            Device->DriverDeviceHandle, &Args)))
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return D3DERR_INVALIDCALL;
    }
    if (Resource != Device->RenderTarget)
    {
        PS4_D3D9_RT_RESOURCE *Previous = Device->RenderTarget;
        Ps4D3d9ResourceBindAddRef(Resource);
        Device->RenderTarget = Resource;
        if (Previous != NULL)
            Ps4D3d9ResourceBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetRenderTarget(
    IDirect3DDevice9Ex *Iface,
    DWORD Index,
    IDirect3DSurface9 **Surface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    if (Index != 0 || Device->RenderTarget == NULL)
        return D3DERR_NOTFOUND;
    Ps4D3d9ResourceAddRef(Device->RenderTarget);
    *Surface = (IDirect3DSurface9 *)Device->RenderTarget;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetDepthStencil(
    IDirect3DDevice9Ex *Iface, IDirect3DSurface9 *Surface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Surface;
    D3DDDIARG_SETDEPTHSTENCIL Args;

    if ((Surface != NULL &&
         (Resource->Usage & D3DUSAGE_DEPTHSTENCIL) == 0) ||
        Device->Funcs.pfnSetDepthStencil == NULL)
        return D3DERR_INVALIDCALL;
    EnterCriticalSection(&Device->TeardownLock);
    ZeroMemory(&Args, sizeof(Args));
    Args.hZBuffer = Resource != NULL ? Resource->hDriverResource : NULL;
    if (FAILED(Device->Funcs.pfnSetDepthStencil(
            Device->DriverDeviceHandle, &Args)))
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return D3DERR_INVALIDCALL;
    }
    if (Resource != Device->DepthStencil)
    {
        PS4_D3D9_RT_RESOURCE *Previous = Device->DepthStencil;
        if (Resource != NULL)
            Ps4D3d9ResourceBindAddRef(Resource);
        Device->DepthStencil = Resource;
        if (Previous != NULL)
            Ps4D3d9ResourceBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetDepthStencil(
    IDirect3DDevice9Ex *Iface, IDirect3DSurface9 **Surface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Surface == NULL)
        return E_POINTER;
    *Surface = NULL;
    if (Device->DepthStencil == NULL)
        return D3DERR_NOTFOUND;
    Ps4D3d9ResourceAddRef(Device->DepthStencil);
    *Surface = (IDirect3DSurface9 *)Device->DepthStencil;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceColorFill(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *Surface,
    const RECT *Rect,
    D3DCOLOR Color)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Surface;
    PS4_D3D9_RT_RESOURCE *Old = Device->RenderTarget;
    D3DDDIARG_SETRENDERTARGET SetTarget;
    D3DDDIARG_CLEAR Clear;
    HRESULT Hr;

    if (Resource == NULL ||
        Device->Funcs.pfnSetRenderTarget == NULL ||
        Device->Funcs.pfnClear == NULL ||
        (Rect != NULL &&
         (Rect->left != 0 || Rect->top != 0 ||
          Rect->right != (LONG)Resource->Width ||
          Rect->bottom != (LONG)Resource->Height)))
        return D3DERR_INVALIDCALL;
    ZeroMemory(&SetTarget, sizeof(SetTarget));
    SetTarget.hRenderTarget = Resource->hDriverResource;
    SetTarget.SubResourceIndex = Resource->Subresource;
    Hr = Device->Funcs.pfnSetRenderTarget(
        Device->DriverDeviceHandle, &SetTarget);
    if (FAILED(Hr))
        return Hr;
    ZeroMemory(&Clear, sizeof(Clear));
    Clear.Flags = D3DCLEAR_TARGET;
    Clear.FillColor = Color;
    Hr = Device->Funcs.pfnClear(
        Device->DriverDeviceHandle, &Clear, 0, NULL);
    if (Old != NULL)
    {
        SetTarget.hRenderTarget = Old->hDriverResource;
        SetTarget.SubResourceIndex = Old->Subresource;
        (VOID)Device->Funcs.pfnSetRenderTarget(
            Device->DriverDeviceHandle, &SetTarget);
    }
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceBeginScene(IDirect3DDevice9Ex *Iface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Device->InScene)
        return D3DERR_INVALIDCALL;
    Device->InScene = TRUE;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceEndScene(IDirect3DDevice9Ex *Iface)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (!Device->InScene)
        return D3DERR_INVALIDCALL;
    Device->InScene = FALSE;
    return Ps4D3d9Flush(Device->DriverDevice);
}

static HRESULT WINAPI
Ps4D3d9DeviceClear(
    IDirect3DDevice9Ex *Iface,
    DWORD RectCount,
    const D3DRECT *Rects,
    DWORD Flags,
    D3DCOLOR Color,
    float Depth,
    DWORD Stencil)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_CLEAR Args;
    if (Device->Funcs.pfnClear == NULL)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Args, sizeof(Args));
    Args.Flags = Flags;
    Args.FillColor = Color;
    Args.FillDepth = Depth;
    Args.FillStencil = Stencil;
    return Device->Funcs.pfnClear(
        Device->DriverDeviceHandle, &Args, RectCount, (const RECT *)Rects);
}

static HRESULT WINAPI
Ps4D3d9DeviceSetTransform(
    IDirect3DDevice9Ex *Iface,
    D3DTRANSFORMSTATETYPE State,
    const D3DMATRIX *Matrix)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_SETTRANSFORM Args;
    if (Matrix == NULL || Device->Funcs.pfnSetTransform == NULL)
        return D3DERR_INVALIDCALL;
    Args.TransformType = State;
    Args.Matrix = *Matrix;
    return Device->Funcs.pfnSetTransform(
        Device->DriverDeviceHandle, &Args);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetTransform(
    IDirect3DDevice9Ex *Iface,
    D3DTRANSFORMSTATETYPE State,
    D3DMATRIX *Matrix)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Matrix == NULL || State >=
            ARRAYSIZE(Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice->Transforms))
        return D3DERR_INVALIDCALL;
    *Matrix = Device->DriverDevice->Transforms[State];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetViewport(
    IDirect3DDevice9Ex *Iface, const D3DVIEWPORT9 *Viewport)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_VIEWPORTINFO Args;
    HRESULT Hr;
    if (Viewport == NULL || Device->Funcs.pfnSetViewport == NULL ||
        Viewport->Width == 0 || Viewport->Height == 0)
        return D3DERR_INVALIDCALL;
    Device->Viewport = *Viewport;
    Device->DriverDevice->Viewport = *Viewport;
    Args.X = Viewport->X;
    Args.Y = Viewport->Y;
    Args.Width = Viewport->Width;
    Args.Height = Viewport->Height;
    Hr = Device->Funcs.pfnSetViewport(
        Device->DriverDeviceHandle, &Args);
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetViewport(
    IDirect3DDevice9Ex *Iface, D3DVIEWPORT9 *Viewport)
{
    if (Viewport == NULL)
        return E_POINTER;
    *Viewport = Ps4D3d9RuntimeDeviceFrom(Iface)->Viewport;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetRenderState(
    IDirect3DDevice9Ex *Iface,
    D3DRENDERSTATETYPE State,
    DWORD Value)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_RENDERSTATE Args;
    if (Device->Funcs.pfnSetRenderState == NULL)
        return E_NOTIMPL;
    Args.State = (D3DDDIRENDERSTATETYPE)State;
    Args.Value = Value;
    return Device->Funcs.pfnSetRenderState(
        Device->DriverDeviceHandle, &Args);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetRenderState(
    IDirect3DDevice9Ex *Iface,
    D3DRENDERSTATETYPE State,
    DWORD *Value)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Value == NULL || (UINT)State >= ARRAYSIZE(Driver->RenderStates))
        return D3DERR_INVALIDCALL;
    *Value = Driver->RenderStates[State];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetTexture(
    IDirect3DDevice9Ex *Iface,
    DWORD Stage,
    IDirect3DBaseTexture9 *Texture)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Texture;
    HRESULT Hr;
    if (Stage >= 8u || Device->Funcs.pfnSetTexture == NULL ||
        (Texture != NULL && Resource->Kind != PS4_RT_RESOURCE_TEXTURE))
        return D3DERR_INVALIDCALL;
    EnterCriticalSection(&Device->TeardownLock);
    Hr = Device->Funcs.pfnSetTexture(
        Device->DriverDeviceHandle, Stage,
        Resource != NULL ? Resource->hDriverResource : NULL);
    if (FAILED(Hr))
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return Hr;
    }
    if (Resource != Device->Textures[Stage])
    {
        PS4_D3D9_RT_RESOURCE *Previous = Device->Textures[Stage];
        if (Resource != NULL)
            Ps4D3d9ResourceBindAddRef(Resource);
        Device->Textures[Stage] = Resource;
        if (Previous != NULL)
            Ps4D3d9ResourceBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetTexture(
    IDirect3DDevice9Ex *Iface,
    DWORD Stage,
    IDirect3DBaseTexture9 **Texture)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Texture == NULL)
        return E_POINTER;
    *Texture = NULL;
    if (Stage >= 8u)
        return D3DERR_INVALIDCALL;
    if (Device->Textures[Stage] == NULL)
        return S_OK;
    Ps4D3d9ResourceAddRef(Device->Textures[Stage]);
    *Texture = (IDirect3DBaseTexture9 *)Device->Textures[Stage];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetTextureStageState(
    IDirect3DDevice9Ex *Iface,
    DWORD Stage,
    D3DTEXTURESTAGESTATETYPE State,
    DWORD Value)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_TEXTURESTAGESTATE Args;
    if (Device->Funcs.pfnSetTextureStageState == NULL ||
        Stage >= 8u)
        return D3DERR_INVALIDCALL;
    Args.Stage = Stage;
    Args.State = (D3DDDITEXTURESTAGESTATETYPE)State;
    Args.Value = Value;
    return Device->Funcs.pfnSetTextureStageState(
        Device->DriverDeviceHandle, &Args);
}

static HRESULT WINAPI
Ps4D3d9DeviceGetTextureStageState(
    IDirect3DDevice9Ex *Iface,
    DWORD Stage,
    D3DTEXTURESTAGESTATETYPE State,
    DWORD *Value)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Value == NULL || Stage >= 8u ||
        (UINT)State >= ARRAYSIZE(Driver->TextureStageStates[0]))
        return D3DERR_INVALIDCALL;
    *Value = Driver->TextureStageStates[Stage][State];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetSamplerState(
    IDirect3DDevice9Ex *Iface,
    DWORD Sampler,
    D3DSAMPLERSTATETYPE State,
    DWORD Value)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Sampler >= 8u || (UINT)State >= ARRAYSIZE(Driver->SamplerStates[0]))
        return D3DERR_INVALIDCALL;
    Driver->SamplerStates[Sampler][State] = Value;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetSamplerState(
    IDirect3DDevice9Ex *Iface,
    DWORD Sampler,
    D3DSAMPLERSTATETYPE State,
    DWORD *Value)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Value == NULL || Sampler >= 8u ||
        (UINT)State >= ARRAYSIZE(Driver->SamplerStates[0]))
        return D3DERR_INVALIDCALL;
    *Value = Driver->SamplerStates[Sampler][State];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetScissorRect(
    IDirect3DDevice9Ex *Iface, const RECT *Rect)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Rect == NULL)
        return D3DERR_INVALIDCALL;
    Device->Scissor = *Rect;
    Device->DriverDevice->Scissor = *Rect;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetScissorRect(
    IDirect3DDevice9Ex *Iface, RECT *Rect)
{
    if (Rect == NULL)
        return E_POINTER;
    *Rect = Ps4D3d9RuntimeDeviceFrom(Iface)->Scissor;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetSoftwareVertexProcessing(
    IDirect3DDevice9Ex *Iface, BOOL Software)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    DWORD Flags = Device->Creation.BehaviorFlags;

    if (Software && !(Flags & D3DCREATE_SOFTWARE_VERTEXPROCESSING) &&
        !(Flags & D3DCREATE_MIXED_VERTEXPROCESSING))
        return D3DERR_INVALIDCALL;
    if (!Software && !(Flags & D3DCREATE_HARDWARE_VERTEXPROCESSING) &&
        !(Flags & D3DCREATE_MIXED_VERTEXPROCESSING))
        return D3DERR_INVALIDCALL;
    Device->SoftwareVertexProcessing = Software;
    return S_OK;
}

static BOOL WINAPI
Ps4D3d9DeviceGetSoftwareVertexProcessing(IDirect3DDevice9Ex *Iface)
{
    return Ps4D3d9RuntimeDeviceFrom(Iface)->SoftwareVertexProcessing;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetNPatchMode(IDirect3DDevice9Ex *Iface, float Segments)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Segments < 0.0f)
        return D3DERR_INVALIDCALL;
    Device->NPatchMode = Segments;
    return S_OK;
}

static float WINAPI
Ps4D3d9DeviceGetNPatchMode(IDirect3DDevice9Ex *Iface)
{
    return Ps4D3d9RuntimeDeviceFrom(Iface)->NPatchMode;
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawPrimitive(
    IDirect3DDevice9Ex *Iface,
    D3DPRIMITIVETYPE Primitive,
    UINT StartVertex,
    UINT PrimitiveCount)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_DRAWPRIMITIVE Args;
    if (!Device->InScene || Device->Funcs.pfnDrawPrimitive == NULL)
        return D3DERR_INVALIDCALL;
    Args.PrimitiveType = Primitive;
    Args.VStart = StartVertex;
    Args.PrimitiveCount = PrimitiveCount;
    return Device->Funcs.pfnDrawPrimitive(
        Device->DriverDeviceHandle, &Args, NULL);
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawIndexedPrimitive(
    IDirect3DDevice9Ex *Iface,
    D3DPRIMITIVETYPE Primitive,
    INT BaseVertexIndex,
    UINT MinVertexIndex,
    UINT NumVertices,
    UINT StartIndex,
    UINT PrimitiveCount)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DDDIARG_DRAWINDEXEDPRIMITIVE Args;
    if (!Device->InScene ||
        Device->Funcs.pfnDrawIndexedPrimitive == NULL)
        return D3DERR_INVALIDCALL;
    Args.PrimitiveType = Primitive;
    Args.BaseVertexIndex = BaseVertexIndex;
    Args.MinIndex = MinVertexIndex;
    Args.NumVertices = NumVertices;
    Args.StartIndex = StartIndex;
    Args.PrimitiveCount = PrimitiveCount;
    return Device->Funcs.pfnDrawIndexedPrimitive(
        Device->DriverDeviceHandle, &Args);
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawPrimitiveUP(
    IDirect3DDevice9Ex *Iface,
    D3DPRIMITIVETYPE Primitive,
    UINT PrimitiveCount,
    const void *Data,
    UINT Stride)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    IDirect3DVertexBuffer9 *Buffer = NULL;
    void *Destination;
    UINT Vertices;
    SIZE_T Bytes;
    HRESULT Hr;

    if (Data == NULL || Stride == 0)
        return D3DERR_INVALIDCALL;
    switch (Primitive)
    {
        case D3DPT_POINTLIST: Vertices = PrimitiveCount; break;
        case D3DPT_LINELIST: Vertices = PrimitiveCount * 2u; break;
        case D3DPT_LINESTRIP: Vertices = PrimitiveCount + 1u; break;
        case D3DPT_TRIANGLELIST: Vertices = PrimitiveCount * 3u; break;
        case D3DPT_TRIANGLESTRIP:
        case D3DPT_TRIANGLEFAN:
            Vertices = PrimitiveCount + 2u;
            break;
        default:
            return D3DERR_INVALIDCALL;
    }

    if (Vertices > UINT_MAX / Stride)
        return D3DERR_OUTOFVIDEOMEMORY;
    Bytes = (SIZE_T)Vertices * Stride;
    Hr = Ps4D3d9DeviceCreateVertexBuffer(
        Iface, (UINT)Bytes, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY,
        Device->Fvf, D3DPOOL_DEFAULT, &Buffer, NULL);
    if (FAILED(Hr))
        return Hr;
    Hr = IDirect3DVertexBuffer9_Lock(
        Buffer, 0, (UINT)Bytes, &Destination, D3DLOCK_DISCARD);
    if (SUCCEEDED(Hr))
    {
        CopyMemory(Destination, Data, Bytes);
        Hr = IDirect3DVertexBuffer9_Unlock(Buffer);
    }
    if (SUCCEEDED(Hr))
    {
        Hr = Ps4D3d9DeviceSetStreamSource(Iface, 0, Buffer, 0, Stride);
        if (SUCCEEDED(Hr))
            Hr = Ps4D3d9DeviceDrawPrimitive(
                Iface, Primitive, 0, PrimitiveCount);
    }
    IDirect3DVertexBuffer9_Release(Buffer);
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawIndexedPrimitiveUP(
    IDirect3DDevice9Ex *Iface,
    D3DPRIMITIVETYPE Primitive,
    UINT MinVertexIndex,
    UINT NumVertices,
    UINT PrimitiveCount,
    const void *IndexData,
    D3DFORMAT IndexFormat,
    const void *VertexData,
    UINT Stride)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    (VOID)Device; (VOID)MinVertexIndex; (VOID)NumVertices;
    (VOID)Primitive; (VOID)PrimitiveCount; (VOID)IndexData;
    (VOID)IndexFormat; (VOID)VertexData; (VOID)Stride;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateVertexDeclaration(
    IDirect3DDevice9Ex *Iface,
    const D3DVERTEXELEMENT9 *Elements,
    IDirect3DVertexDeclaration9 **Declaration)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_DECLARATION *Object;
    UINT Count;

    if (Declaration == NULL)
        return E_POINTER;
    *Declaration = NULL;
    if (Elements == NULL)
        return D3DERR_INVALIDCALL;
    for (Count = 0; Count < 32; ++Count)
    {
        if (Elements[Count].Stream == 0xff)
            break;
    }
    if (Count >= 32)
        return D3DERR_INVALIDCALL;
    ++Count;
    Object = (PS4_D3D9_RT_DECLARATION *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Object));
    if (Object == NULL)
        return E_OUTOFMEMORY;
    Object->iface.lpVtbl = &Ps4D3d9DeclarationVtbl;
    Object->References = 1;
    Object->Device = Device;
    Object->OwnsDeviceReference = TRUE;
    Object->Count = Count;
    CopyMemory(Object->Elements, Elements,
               Count * sizeof(Object->Elements[0]));
    IDirect3DDevice9Ex_AddRef(Iface);
    *Declaration = &Object->iface;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetVertexDeclaration(
    IDirect3DDevice9Ex *Iface,
    IDirect3DVertexDeclaration9 *Declaration)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_DECLARATION *Object = NULL;

    if (Declaration != NULL)
    {
        Object = CONTAINING_RECORD(
            Declaration, PS4_D3D9_RT_DECLARATION, iface);
        if (Object->Device != Device ||
            FAILED(Ps4D3d9SetVertexLayout(
                Device->DriverDevice, Object->Elements, Object->Count)))
            return D3DERR_INVALIDCALL;
    }
    EnterCriticalSection(&Device->TeardownLock);
    if (Object != Device->VertexDeclaration)
    {
        PS4_D3D9_RT_DECLARATION *Previous =
            Device->VertexDeclaration;
        if (Object != NULL)
            Ps4D3d9DeclarationBindAddRef(Object);
        Device->VertexDeclaration = Object;
        if (Previous != NULL)
            Ps4D3d9DeclarationBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetVertexDeclaration(
    IDirect3DDevice9Ex *Iface,
    IDirect3DVertexDeclaration9 **Declaration)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Declaration == NULL)
        return E_POINTER;
    *Declaration = NULL;
    if (Device->VertexDeclaration == NULL)
        return D3DERR_NOTFOUND;
    IDirect3DVertexDeclaration9_AddRef(&Device->VertexDeclaration->iface);
    *Declaration = &Device->VertexDeclaration->iface;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetFVF(IDirect3DDevice9Ex *Iface, DWORD Fvf)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    HRESULT Hr;

    EnterCriticalSection(&Device->TeardownLock);
    Hr = Ps4D3d9SetFvf(Device->DriverDevice, Fvf);
    if (SUCCEEDED(Hr))
    {
        PS4_D3D9_RT_DECLARATION *Previous =
            Device->VertexDeclaration;
        Device->Fvf = Fvf;
        Device->VertexDeclaration = NULL;
        if (Previous != NULL)
            Ps4D3d9DeclarationBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetFVF(IDirect3DDevice9Ex *Iface, DWORD *Fvf)
{
    if (Fvf == NULL)
        return E_POINTER;
    *Fvf = Ps4D3d9RuntimeDeviceFrom(Iface)->Fvf;
    return S_OK;
}

static UINT
Ps4D3d9BytecodeSize(const DWORD *Bytecode)
{
    UINT Position = 1, Length;
    if (Bytecode == NULL)
        return 0;
    while (Position < PS4D3D9_MAX_SHADER_DWORDS)
    {
        UINT Token = Bytecode[Position];
        UINT Op = Token & D3DSI_OPCODE_MASK;
        if (Op == D3DSIO_END)
            return (Position + 1u) * sizeof(DWORD);
        if (Op == D3DSIO_COMMENT)
            Length = 1u + ((Token & D3DSI_COMMENTSIZE_MASK) >>
                            D3DSI_COMMENTSIZE_SHIFT);
        else
            Length = 1u + ((Token & D3DSI_INSTLENGTH_MASK) >>
                           D3DSI_INSTLENGTH_SHIFT);
        if (Length == 0 || Length > PS4D3D9_MAX_SHADER_DWORDS - Position)
            return 0;
        Position += Length;
    }
    return 0;
}

static HRESULT
Ps4D3d9DeviceCreateShaderObject(
    PS4_D3D9_RUNTIME_DEVICE *Device,
    PS4_GCN_STAGE Stage,
    const DWORD *Bytecode,
    PS4_D3D9_RT_SHADER **Out)
{
    PS4_D3D9_RT_SHADER *Shader;
    UINT Bytes = Ps4D3d9BytecodeSize(Bytecode);
    HRESULT Hr;

    if (Bytes == 0 || Out == NULL)
        return D3DERR_INVALIDCALL;
    Shader = (PS4_D3D9_RT_SHADER *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Shader));
    if (Shader == NULL)
        return E_OUTOFMEMORY;
    Shader->lpVtbl = Stage == PS4_GCN_STAGE_VS ?
        (void *)&Ps4D3d9VertexShaderVtbl : (void *)&Ps4D3d9PixelShaderVtbl;
    Shader->References = 1;
    Shader->Device = Device;
    Shader->Stage = Stage;
    Shader->OwnsDeviceReference = TRUE;
    if (Stage == PS4_GCN_STAGE_VS &&
        Device->Funcs.pfnCreateVertexShaderFunc != NULL)
    {
        D3DDDIARG_CREATEVERTEXSHADERFUNC Create = {0};
        Create.Size = Bytes;
        Hr = Device->Funcs.pfnCreateVertexShaderFunc(
            Device->DriverDeviceHandle, &Create, (const UINT *)Bytecode);
        if (SUCCEEDED(Hr))
            Shader->DriverShader =
                (PS4_D3D9_SHADER *)Create.ShaderHandle;
    }
    else if (Stage == PS4_GCN_STAGE_PS &&
             Device->Funcs.pfnCreatePixelShader != NULL)
    {
        D3DDDIARG_CREATEPIXELSHADER Create = {0};
        Create.CodeSize = Bytes;
        Hr = Device->Funcs.pfnCreatePixelShader(
            Device->DriverDeviceHandle, &Create, (const UINT *)Bytecode);
        if (SUCCEEDED(Hr))
            Shader->DriverShader =
                (PS4_D3D9_SHADER *)Create.ShaderHandle;
    }
    else
        Hr = E_NOTIMPL;
    if (FAILED(Hr))
    {
        HeapFree(GetProcessHeap(), 0, Shader);
        return Hr;
    }
    IDirect3DDevice9Ex_AddRef(&Device->IDirect3DDevice9Ex_iface);
    *Out = Shader;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateVertexShader(
    IDirect3DDevice9Ex *Iface,
    const DWORD *Bytecode,
    IDirect3DVertexShader9 **Shader)
{
    PS4_D3D9_RT_SHADER *Object;
    HRESULT Hr;
    if (Shader == NULL)
        return E_POINTER;
    *Shader = NULL;
    Hr = Ps4D3d9DeviceCreateShaderObject(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        PS4_GCN_STAGE_VS, Bytecode, &Object);
    if (SUCCEEDED(Hr))
        *Shader = (IDirect3DVertexShader9 *)Object;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetVertexShader(
    IDirect3DDevice9Ex *Iface, IDirect3DVertexShader9 *Shader)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_SHADER *Object =
        (PS4_D3D9_RT_SHADER *)Shader;
    D3DDDIARG_CREATEVERTEXSHADERFUNC Create = {0};
    HANDLE DriverShader = NULL;
    HRESULT Hr;
    (VOID)Create;
    if (Device->Funcs.pfnSetVertexShaderFunc == NULL ||
        (Shader != NULL && Object->Device != Device))
        return D3DERR_INVALIDCALL;
    if (Object != NULL)
        DriverShader = (HANDLE)Object->DriverShader;
    Hr = Device->Funcs.pfnSetVertexShaderFunc(
        Device->DriverDeviceHandle, DriverShader);
    if (FAILED(Hr))
        return Hr;
    if (Object != Device->VertexShader)
    {
        PS4_D3D9_RT_SHADER *Previous = Device->VertexShader;
        if (Object != NULL)
            Ps4D3d9ShaderAddRef(Object);
        Device->VertexShader = Object;
        if (Previous != NULL)
            Ps4D3d9ShaderRelease(Previous);
    }
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetVertexShader(
    IDirect3DDevice9Ex *Iface, IDirect3DVertexShader9 **Shader)
{
    PS4_D3D9_RT_SHADER *Object =
        Ps4D3d9RuntimeDeviceFrom(Iface)->VertexShader;
    if (Shader == NULL)
        return E_POINTER;
    *Shader = NULL;
    if (Object != NULL)
    {
        Ps4D3d9ShaderAddRef(Object);
        *Shader = (IDirect3DVertexShader9 *)Object;
    }
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreatePixelShader(
    IDirect3DDevice9Ex *Iface,
    const DWORD *Bytecode,
    IDirect3DPixelShader9 **Shader)
{
    PS4_D3D9_RT_SHADER *Object;
    HRESULT Hr;
    if (Shader == NULL)
        return E_POINTER;
    *Shader = NULL;
    Hr = Ps4D3d9DeviceCreateShaderObject(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        PS4_GCN_STAGE_PS, Bytecode, &Object);
    if (SUCCEEDED(Hr))
        *Shader = (IDirect3DPixelShader9 *)Object;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetPixelShader(
    IDirect3DDevice9Ex *Iface, IDirect3DPixelShader9 *Shader)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_SHADER *Object =
        (PS4_D3D9_RT_SHADER *)Shader;
    HRESULT Hr;
    if (Device->Funcs.pfnSetPixelShader == NULL ||
        (Shader != NULL && Object->Device != Device))
        return D3DERR_INVALIDCALL;
    Hr = Device->Funcs.pfnSetPixelShader(
        Device->DriverDeviceHandle,
        Object != NULL ? (HANDLE)Object->DriverShader : NULL);
    if (FAILED(Hr))
        return Hr;
    if (Object != Device->PixelShader)
    {
        PS4_D3D9_RT_SHADER *Previous = Device->PixelShader;
        if (Object != NULL)
            Ps4D3d9ShaderAddRef(Object);
        Device->PixelShader = Object;
        if (Previous != NULL)
            Ps4D3d9ShaderRelease(Previous);
    }
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetPixelShader(
    IDirect3DDevice9Ex *Iface, IDirect3DPixelShader9 **Shader)
{
    PS4_D3D9_RT_SHADER *Object =
        Ps4D3d9RuntimeDeviceFrom(Iface)->PixelShader;
    if (Shader == NULL)
        return E_POINTER;
    *Shader = NULL;
    if (Object != NULL)
    {
        Ps4D3d9ShaderAddRef(Object);
        *Shader = (IDirect3DPixelShader9 *)Object;
    }
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetVertexShaderConstantF(
    IDirect3DDevice9Ex *Iface,
    UINT Register,
    const float *Data,
    UINT Count)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Data == NULL || Register >= 256u ||
        Count > 256u - Register)
        return D3DERR_INVALIDCALL;
    CopyMemory(&Driver->VertexConstants[Register], Data,
               (SIZE_T)Count * 4u * sizeof(float));
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetVertexShaderConstantF(
    IDirect3DDevice9Ex *Iface,
    UINT Register,
    float *Data,
    UINT Count)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Data == NULL || Register >= 256u ||
        Count > 256u - Register)
        return D3DERR_INVALIDCALL;
    CopyMemory(Data, &Driver->VertexConstants[Register],
               (SIZE_T)Count * 4u * sizeof(float));
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetPixelShaderConstantF(
    IDirect3DDevice9Ex *Iface,
    UINT Register,
    const float *Data,
    UINT Count)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Data == NULL || Register >= 32u ||
        Count > 32u - Register)
        return D3DERR_INVALIDCALL;
    CopyMemory(&Driver->PixelConstants[Register], Data,
               (SIZE_T)Count * 4u * sizeof(float));
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetPixelShaderConstantF(
    IDirect3DDevice9Ex *Iface,
    UINT Register,
    float *Data,
    UINT Count)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Data == NULL || Register >= 32u ||
        Count > 32u - Register)
        return D3DERR_INVALIDCALL;
    CopyMemory(Data, &Driver->PixelConstants[Register],
               (SIZE_T)Count * 4u * sizeof(float));
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetStreamSource(
    IDirect3DDevice9Ex *Iface,
    UINT Stream,
    IDirect3DVertexBuffer9 *Buffer,
    UINT Offset,
    UINT Stride)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Buffer;
    D3DDDIARG_SETSTREAMSOURCE Args;
    HRESULT Hr;

    if (Stream >= PS4D3D9_MAX_VERTEX_STREAMS ||
        Device->Funcs.pfnSetStreamSource == NULL ||
        (Buffer != NULL &&
         Resource->Kind != PS4_RT_RESOURCE_VERTEX_BUFFER))
        return D3DERR_INVALIDCALL;
    EnterCriticalSection(&Device->TeardownLock);
    ZeroMemory(&Args, sizeof(Args));
    Args.Stream = Stream;
    Args.hVertexBuffer = Resource != NULL ?
        Resource->hDriverResource : NULL;
    Args.Offset = Offset;
    Args.Stride = Stride;
    Hr = Device->Funcs.pfnSetStreamSource(
        Device->DriverDeviceHandle, &Args);
    if (FAILED(Hr))
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return Hr;
    }
    if (Resource != Device->Streams[Stream])
    {
        PS4_D3D9_RT_RESOURCE *Previous = Device->Streams[Stream];
        if (Resource != NULL)
            Ps4D3d9ResourceBindAddRef(Resource);
        Device->Streams[Stream] = Resource;
        if (Previous != NULL)
            Ps4D3d9ResourceBindRelease(Previous);
    }
    Device->StreamOffsets[Stream] = Offset;
    Device->StreamStrides[Stream] = Stride;
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetStreamSource(
    IDirect3DDevice9Ex *Iface,
    UINT Stream,
    IDirect3DVertexBuffer9 **Buffer,
    UINT *Offset,
    UINT *Stride)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Buffer == NULL || Offset == NULL || Stride == NULL ||
        Stream >= PS4D3D9_MAX_VERTEX_STREAMS)
        return D3DERR_INVALIDCALL;
    *Buffer = NULL;
    if (Device->Streams[Stream] != NULL)
    {
        Ps4D3d9ResourceAddRef(Device->Streams[Stream]);
        *Buffer = (IDirect3DVertexBuffer9 *)Device->Streams[Stream];
    }
    *Offset = Device->StreamOffsets[Stream];
    *Stride = Device->StreamStrides[Stream];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetIndices(
    IDirect3DDevice9Ex *Iface, IDirect3DIndexBuffer9 *Buffer)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_RESOURCE *Resource =
        (PS4_D3D9_RT_RESOURCE *)Buffer;
    D3DDDIARG_SETINDICES Args;
    HRESULT Hr;
    if (Device->Funcs.pfnSetIndices == NULL ||
        (Buffer != NULL && Resource->Kind != PS4_RT_RESOURCE_INDEX_BUFFER))
        return D3DERR_INVALIDCALL;
    EnterCriticalSection(&Device->TeardownLock);
    ZeroMemory(&Args, sizeof(Args));
    Args.hIndexBuffer = Resource != NULL ?
        Resource->hDriverResource : NULL;
    Args.Stride = Resource == NULL ? 2u :
        Resource->Format == D3DFMT_INDEX32 ? 4u : 2u;
    Hr = Device->Funcs.pfnSetIndices(
        Device->DriverDeviceHandle, &Args);
    if (FAILED(Hr))
    {
        LeaveCriticalSection(&Device->TeardownLock);
        return Hr;
    }
    if (Resource != Device->IndexBuffer)
    {
        PS4_D3D9_RT_RESOURCE *Previous = Device->IndexBuffer;
        if (Resource != NULL)
            Ps4D3d9ResourceBindAddRef(Resource);
        Device->IndexBuffer = Resource;
        if (Previous != NULL)
            Ps4D3d9ResourceBindRelease(Previous);
    }
    LeaveCriticalSection(&Device->TeardownLock);
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetIndices(
    IDirect3DDevice9Ex *Iface, IDirect3DIndexBuffer9 **Buffer)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Buffer == NULL)
        return E_POINTER;
    *Buffer = NULL;
    if (Device->IndexBuffer != NULL)
    {
        Ps4D3d9ResourceAddRef(Device->IndexBuffer);
        *Buffer = (IDirect3DIndexBuffer9 *)Device->IndexBuffer;
    }
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateQuery(
    IDirect3DDevice9Ex *Iface,
    D3DQUERYTYPE Type,
    IDirect3DQuery9 **Query)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    PS4_D3D9_RT_QUERY *Object;
    D3DDDIARG_CREATEQUERY Args;
    HRESULT Hr;

    if (Query == NULL)
        return E_POINTER;
    *Query = NULL;
    if (Device->Funcs.pfnCreateQuery == NULL ||
        Ps4D3d9QueryType(Type) == 0)
        return D3DERR_NOTAVAILABLE;
    Object = (PS4_D3D9_RT_QUERY *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Object));
    if (Object == NULL)
        return E_OUTOFMEMORY;
    Object->iface.lpVtbl = &Ps4D3d9QueryVtbl;
    Object->References = 1;
    Object->Device = Device;
    Object->Type = Type;
    Args.QueryType = Ps4D3d9QueryType(Type);
    Args.hQuery = (HANDLE)Object;
    Hr = Device->Funcs.pfnCreateQuery(
        Device->DriverDeviceHandle, &Args);
    if (FAILED(Hr))
    {
        HeapFree(GetProcessHeap(), 0, Object);
        return Hr;
    }
    Object->hDriverQuery = Args.hQuery;
    IDirect3DDevice9Ex_AddRef(Iface);
    *Query = &Object->iface;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetMaximumFrameLatency(
    IDirect3DDevice9Ex *Iface, UINT MaxLatency)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (MaxLatency == 0 || MaxLatency > 16)
        return D3DERR_INVALIDCALL;
    Device->MaxFrameLatency = MaxLatency;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetMaximumFrameLatency(
    IDirect3DDevice9Ex *Iface, UINT *MaxLatency)
{
    if (MaxLatency == NULL)
        return E_POINTER;
    *MaxLatency = Ps4D3d9RuntimeDeviceFrom(Iface)->MaxFrameLatency;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetGPUThreadPriority(
    IDirect3DDevice9Ex *Iface, INT Priority)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Priority < -7 || Priority > 7)
        return E_INVALIDARG;
    Device->ThreadPriority = Priority;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetGPUThreadPriority(
    IDirect3DDevice9Ex *Iface, INT *Priority)
{
    if (Priority == NULL)
        return E_POINTER;
    *Priority = Ps4D3d9RuntimeDeviceFrom(Iface)->ThreadPriority;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceCheckDeviceState(IDirect3DDevice9Ex *Iface, HWND Window)
{
    (VOID)Window;
    return Ps4D3d9DeviceTestCooperativeLevel(Iface);
}

static HRESULT WINAPI
Ps4D3d9DevicePresentEx(
    IDirect3DDevice9Ex *Iface,
    const RECT *Source,
    const RECT *Destination,
    HWND Window,
    const RGNDATA *Dirty,
    DWORD Flags)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Device->ImplicitSwapChain == NULL)
        return D3DERR_DEVICELOST;
    return Ps4D3d9SwapChainPresent(
        Device->ImplicitSwapChain,
        Source, Destination, Window, Dirty, Flags);
}

static HRESULT WINAPI
Ps4D3d9DeviceResetEx(
    IDirect3DDevice9Ex *Iface,
    D3DPRESENT_PARAMETERS *Parameters,
    D3DDISPLAYMODEEX *Mode)
{
    HRESULT Hr = Ps4D3d9DeviceReset(Iface, Parameters);
    if (SUCCEEDED(Hr) && Mode != NULL)
        Ps4D3d9RuntimeDeviceFrom(Iface)->DisplayModeEx = *Mode;
    return Hr;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetDisplayModeEx(
    IDirect3DDevice9Ex *Iface,
    UINT SwapChain,
    D3DDISPLAYMODEEX *Mode,
    D3DDISPLAYROTATION *Rotation)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (SwapChain != 0 || Device->ImplicitSwapChain == NULL)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9SwapChainGetDisplayModeEx(
        Device->ImplicitSwapChain, Mode, Rotation);
}

static HRESULT WINAPI
Ps4D3d9DeviceSetCursorProperties(
    IDirect3DDevice9Ex *Iface,
    UINT X,
    UINT Y,
    IDirect3DSurface9 *Bitmap)
{
    (VOID)Iface; (VOID)X; (VOID)Y; (VOID)Bitmap;
    return D3DERR_NOTAVAILABLE;
}

static VOID WINAPI
Ps4D3d9DeviceSetCursorPosition(
    IDirect3DDevice9Ex *Iface, int X, int Y, DWORD Flags)
{
    (VOID)Iface; (VOID)X; (VOID)Y; (VOID)Flags;
}

static BOOL WINAPI
Ps4D3d9DeviceShowCursor(IDirect3DDevice9Ex *Iface, BOOL Show)
{
    (VOID)Iface; (VOID)Show;
    return FALSE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetDialogBoxMode(IDirect3DDevice9Ex *Iface, BOOL Enable)
{
    (VOID)Iface; (VOID)Enable;
    return S_OK;
}

static VOID WINAPI
Ps4D3d9DeviceSetGammaRamp(
    IDirect3DDevice9Ex *Iface, UINT SwapChain, DWORD Flags,
    const D3DGAMMARAMP *Ramp)
{
    (VOID)Iface; (VOID)SwapChain; (VOID)Flags; (VOID)Ramp;
}

static VOID WINAPI
Ps4D3d9DeviceGetGammaRamp(
    IDirect3DDevice9Ex *Iface, UINT SwapChain, D3DGAMMARAMP *Ramp)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    (VOID)SwapChain;
    if (Ramp != NULL)
    {
        HDC Dc = GetDC(NULL);
        if (Dc == NULL || !GetDeviceGammaRamp(Dc, Ramp))
            ZeroMemory(Ramp, sizeof(*Ramp));
        if (Dc != NULL)
            ReleaseDC(NULL, Dc);
    }
    (VOID)Device;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateVolumeTexture(
    IDirect3DDevice9Ex *Iface,
    UINT Width, UINT Height, UINT Depth, UINT Levels,
    DWORD Usage, D3DFORMAT Format, D3DPOOL Pool,
    IDirect3DVolumeTexture9 **Texture, HANDLE *SharedHandle)
{
    (VOID)Iface; (VOID)Width; (VOID)Height; (VOID)Depth;
    (VOID)Levels; (VOID)Usage; (VOID)Format; (VOID)Pool;
    (VOID)SharedHandle;
    if (Texture != NULL)
        *Texture = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateCubeTexture(
    IDirect3DDevice9Ex *Iface,
    UINT EdgeLength, UINT Levels, DWORD Usage,
    D3DFORMAT Format, D3DPOOL Pool,
    IDirect3DCubeTexture9 **Texture, HANDLE *SharedHandle)
{
    (VOID)Iface; (VOID)EdgeLength; (VOID)Levels; (VOID)Usage;
    (VOID)Format; (VOID)Pool; (VOID)SharedHandle;
    if (Texture != NULL)
        *Texture = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceMultiplyTransform(
    IDirect3DDevice9Ex *Iface,
    D3DTRANSFORMSTATETYPE State,
    const D3DMATRIX *Matrix)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    D3DMATRIX Result = {0};
    UINT Row, Column, K;
    if (Matrix == NULL || State >= ARRAYSIZE(Driver->Transforms))
        return D3DERR_INVALIDCALL;
    for (Row = 0; Row < 4; ++Row)
        for (Column = 0; Column < 4; ++Column)
            for (K = 0; K < 4; ++K)
                Result.m[Row][Column] +=
                    Driver->Transforms[State].m[Row][K] *
                    Matrix->m[K][Column];
    Driver->Transforms[State] = Result;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetMaterial(
    IDirect3DDevice9Ex *Iface, const D3DMATERIAL9 *Material)
{
    if (Material == NULL)
        return D3DERR_INVALIDCALL;
    Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice->Material = *Material;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetMaterial(
    IDirect3DDevice9Ex *Iface, D3DMATERIAL9 *Material)
{
    if (Material == NULL)
        return E_POINTER;
    *Material = Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice->Material;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetLight(
    IDirect3DDevice9Ex *Iface, DWORD Index, const D3DLIGHT9 *Light)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Light == NULL || Index >= ARRAYSIZE(Driver->Lights))
        return D3DERR_INVALIDCALL;
    Driver->Lights[Index] = *Light;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetLight(
    IDirect3DDevice9Ex *Iface, DWORD Index, D3DLIGHT9 *Light)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Light == NULL || Index >= ARRAYSIZE(Driver->Lights))
        return D3DERR_INVALIDCALL;
    *Light = Driver->Lights[Index];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceLightEnable(
    IDirect3DDevice9Ex *Iface, DWORD Index, BOOL Enable)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Index >= ARRAYSIZE(Driver->Lights))
        return D3DERR_INVALIDCALL;
    Driver->LightEnabled[Index] = Enable;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetLightEnable(
    IDirect3DDevice9Ex *Iface, DWORD Index, BOOL *Enable)
{
    PS4_D3D9_DEVICE *Driver =
        Ps4D3d9RuntimeDeviceFrom(Iface)->DriverDevice;
    if (Enable == NULL || Index >= ARRAYSIZE(Driver->Lights))
        return D3DERR_INVALIDCALL;
    *Enable = Driver->LightEnabled[Index];
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetClipPlane(
    IDirect3DDevice9Ex *Iface, DWORD Index, const float *Plane)
{
    (VOID)Iface; (VOID)Index; (VOID)Plane;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetClipPlane(
    IDirect3DDevice9Ex *Iface, DWORD Index, float *Plane)
{
    (VOID)Iface; (VOID)Index; (VOID)Plane;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateStateBlock(
    IDirect3DDevice9Ex *Iface, D3DSTATEBLOCKTYPE Type,
    IDirect3DStateBlock9 **StateBlock)
{
    (VOID)Iface; (VOID)Type;
    if (StateBlock != NULL)
        *StateBlock = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceBeginStateBlock(IDirect3DDevice9Ex *Iface)
{
    (VOID)Iface;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceEndStateBlock(
    IDirect3DDevice9Ex *Iface, IDirect3DStateBlock9 **StateBlock)
{
    (VOID)Iface;
    if (StateBlock != NULL)
        *StateBlock = NULL;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetClipStatus(
    IDirect3DDevice9Ex *Iface, const D3DCLIPSTATUS9 *Status)
{
    (VOID)Iface; (VOID)Status;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetClipStatus(
    IDirect3DDevice9Ex *Iface, D3DCLIPSTATUS9 *Status)
{
    (VOID)Iface; (VOID)Status;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceValidateDevice(
    IDirect3DDevice9Ex *Iface, DWORD *Passes)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    if (Passes == NULL)
        return E_POINTER;
    if (Device->RenderTarget == NULL ||
        (Device->VertexShader == NULL && Device->DriverDevice->FixedVertexShader == NULL) ||
        (Device->PixelShader == NULL && Device->DriverDevice->FixedPixelShader == NULL))
        return D3DERR_INVALIDCALL;
    *Passes = 1;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetPaletteEntries(
    IDirect3DDevice9Ex *Iface, UINT Palette, const PALETTEENTRY *Entries)
{
    (VOID)Iface; (VOID)Palette; (VOID)Entries;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetPaletteEntries(
    IDirect3DDevice9Ex *Iface, UINT Palette, PALETTEENTRY *Entries)
{
    (VOID)Iface; (VOID)Palette; (VOID)Entries;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetCurrentTexturePalette(
    IDirect3DDevice9Ex *Iface, UINT Palette)
{
    (VOID)Iface; (VOID)Palette;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetCurrentTexturePalette(
    IDirect3DDevice9Ex *Iface, UINT *Palette)
{
    (VOID)Iface; (VOID)Palette;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetVertexShaderConstantI(
    IDirect3DDevice9Ex *Iface, UINT Register, const int *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetVertexShaderConstantI(
    IDirect3DDevice9Ex *Iface, UINT Register, int *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetVertexShaderConstantB(
    IDirect3DDevice9Ex *Iface, UINT Register, const BOOL *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetVertexShaderConstantB(
    IDirect3DDevice9Ex *Iface, UINT Register, BOOL *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetPixelShaderConstantI(
    IDirect3DDevice9Ex *Iface, UINT Register, const int *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetPixelShaderConstantI(
    IDirect3DDevice9Ex *Iface, UINT Register, int *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetPixelShaderConstantB(
    IDirect3DDevice9Ex *Iface, UINT Register, const BOOL *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetPixelShaderConstantB(
    IDirect3DDevice9Ex *Iface, UINT Register, BOOL *Data, UINT Count)
{
    (VOID)Iface; (VOID)Register; (VOID)Data; (VOID)Count;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetStreamSourceFreq(
    IDirect3DDevice9Ex *Iface, UINT Stream, UINT Frequency)
{
    (VOID)Iface; (VOID)Stream; (VOID)Frequency;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceGetStreamSourceFreq(
    IDirect3DDevice9Ex *Iface, UINT Stream, UINT *Frequency)
{
    if (Frequency == NULL)
        return E_POINTER;
    (VOID)Iface; (VOID)Stream;
    *Frequency = 1;
    return S_OK;
}

static HRESULT WINAPI
Ps4D3d9DeviceProcessVertices(
    IDirect3DDevice9Ex *Iface, UINT SourceStart, UINT Destination,
    UINT VertexCount, IDirect3DVertexBuffer9 *DestinationBuffer,
    IDirect3DVertexDeclaration9 *Declaration, DWORD Flags)
{
    (VOID)Iface; (VOID)SourceStart; (VOID)Destination; (VOID)VertexCount;
    (VOID)DestinationBuffer; (VOID)Declaration; (VOID)Flags;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawRectPatch(
    IDirect3DDevice9Ex *Iface, UINT Handle, const float *Segments,
    const D3DRECTPATCH_INFO *Patch)
{
    (VOID)Iface; (VOID)Handle; (VOID)Segments; (VOID)Patch;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceDrawTriPatch(
    IDirect3DDevice9Ex *Iface, UINT Handle, const float *Segments,
    const D3DTRIPATCH_INFO *Patch)
{
    (VOID)Iface; (VOID)Handle; (VOID)Segments; (VOID)Patch;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceDeletePatch(IDirect3DDevice9Ex *Iface, UINT Handle)
{
    (VOID)Iface; (VOID)Handle;
    return D3DERR_INVALIDCALL;
}

static HRESULT WINAPI
Ps4D3d9DeviceSetConvolutionMonoKernel(
    IDirect3DDevice9Ex *Iface, UINT Width, UINT Height,
    float *Rows, float *Columns)
{
    (VOID)Iface; (VOID)Width; (VOID)Height; (VOID)Rows; (VOID)Columns;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceComposeRects(
    IDirect3DDevice9Ex *Iface,
    IDirect3DSurface9 *Source,
    IDirect3DSurface9 *Destination,
    IDirect3DVertexBuffer9 *SourceDescriptors,
    UINT RectCount,
    IDirect3DVertexBuffer9 *DestinationDescriptors,
    D3DCOMPOSERECTSOP Operation,
    INT OffsetX,
    INT OffsetY)
{
    (VOID)Iface; (VOID)Source; (VOID)Destination;
    (VOID)SourceDescriptors; (VOID)RectCount;
    (VOID)DestinationDescriptors; (VOID)Operation;
    (VOID)OffsetX; (VOID)OffsetY;
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceWaitForVBlank(
    IDirect3DDevice9Ex *Iface, UINT SwapChain)
{
    PS4_D3D9_RUNTIME_DEVICE *Device =
        Ps4D3d9RuntimeDeviceFrom(Iface);
    D3DKMT_WAITFORVERTICALBLANKEVENT Event;
    if (SwapChain != 0)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&Event, sizeof(Event));
    Event.hAdapter = Device->Runtime->hAdapter;
    Event.hDevice = Device->hKmDevice;
    Event.VidPnSourceId = Device->Runtime->VidPnSourceId;
    return Ps4D3d9StatusToHr(
        D3DKMTWaitForVerticalBlankEvent(&Event));
}

static HRESULT WINAPI
Ps4D3d9DeviceCheckResourceResidency(
    IDirect3DDevice9Ex *Iface,
    IDirect3DResource9 **Resources,
    UINT32 Count)
{
    PS4_D3D9_RT_RESOURCE *Resource;
    UINT Index;
    (VOID)Iface;
    if (Resources == NULL || Count == 0)
        return D3DERR_INVALIDCALL;
    for (Index = 0; Index < Count; ++Index)
    {
        Resource = (PS4_D3D9_RT_RESOURCE *)Resources[Index];
        if (Resource == NULL || Resource->hDriverResource == NULL)
            return D3DERR_INVALIDCALL;
    }
    return D3DERR_NOTAVAILABLE;
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateRenderTargetEx(
    IDirect3DDevice9Ex *Iface,
    UINT Width, UINT Height, D3DFORMAT Format,
    D3DMULTISAMPLE_TYPE MultiSample, DWORD Quality, BOOL Lockable,
    IDirect3DSurface9 **Surface, HANDLE *SharedHandle, DWORD Usage)
{
    (VOID)Usage;
    return Ps4D3d9DeviceCreateRenderTarget(
        Iface, Width, Height, Format, MultiSample, Quality,
        Lockable, Surface, SharedHandle);
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateOffscreenPlainSurfaceEx(
    IDirect3DDevice9Ex *Iface,
    UINT Width, UINT Height, D3DFORMAT Format, D3DPOOL Pool,
    IDirect3DSurface9 **Surface, HANDLE *SharedHandle, DWORD Usage)
{
    if ((Usage & ~D3DUSAGE_RESTRICTED_CONTENT) != 0)
        return D3DERR_INVALIDCALL;
    return Ps4D3d9DeviceCreateOffscreenPlainSurface(
        Iface, Width, Height, Format, Pool, Surface, SharedHandle);
}

static HRESULT WINAPI
Ps4D3d9DeviceCreateDepthStencilSurfaceEx(
    IDirect3DDevice9Ex *Iface,
    UINT Width, UINT Height, D3DFORMAT Format,
    D3DMULTISAMPLE_TYPE MultiSample, DWORD Quality, BOOL Discard,
    IDirect3DSurface9 **Surface, HANDLE *SharedHandle, DWORD Usage)
{
    (VOID)Discard;
    if (Surface == NULL)
        return E_POINTER;
    if ((Usage & ~D3DUSAGE_RESTRICTED_CONTENT) != 0)
        return D3DERR_INVALIDCALL;
    *Surface = NULL;
    if (SharedHandle != NULL)
        return D3DERR_NOTAVAILABLE;
    if (MultiSample != D3DMULTISAMPLE_NONE || Quality != 0)
        return D3DERR_NOTAVAILABLE;
    return Ps4D3d9DeviceCreateSurface(
        Ps4D3d9RuntimeDeviceFrom(Iface),
        Width, Height, Format,
        D3DUSAGE_DEPTHSTENCIL | Usage,
        D3DPOOL_DEFAULT, Surface);
}

static struct IDirect3DDevice9ExVtbl Ps4D3d9DeviceVtbl =
{
    Ps4D3d9DeviceQueryInterface,
    Ps4D3d9DeviceAddRef,
    Ps4D3d9DeviceRelease,
    Ps4D3d9DeviceTestCooperativeLevel,
    Ps4D3d9DeviceGetAvailableTextureMem,
    Ps4D3d9DeviceEvictManagedResources,
    Ps4D3d9DeviceGetDirect3D,
    Ps4D3d9DeviceGetCaps,
    Ps4D3d9DeviceGetDisplayMode,
    Ps4D3d9DeviceGetCreationParameters,
    Ps4D3d9DeviceSetCursorProperties,
    Ps4D3d9DeviceSetCursorPosition,
    Ps4D3d9DeviceShowCursor,
    Ps4D3d9DeviceCreateAdditionalSwapChain,
    Ps4D3d9DeviceGetSwapChain,
    Ps4D3d9DeviceGetNumberOfSwapChains,
    Ps4D3d9DeviceReset,
    Ps4D3d9DevicePresent,
    Ps4D3d9DeviceGetBackBuffer,
    Ps4D3d9DeviceGetRasterStatus,
    Ps4D3d9DeviceSetDialogBoxMode,
    Ps4D3d9DeviceSetGammaRamp,
    Ps4D3d9DeviceGetGammaRamp,
    Ps4D3d9DeviceCreateTexture,
    Ps4D3d9DeviceCreateVolumeTexture,
    Ps4D3d9DeviceCreateCubeTexture,
    Ps4D3d9DeviceCreateVertexBuffer,
    Ps4D3d9DeviceCreateIndexBuffer,
    Ps4D3d9DeviceCreateRenderTarget,
    Ps4D3d9DeviceCreateDepthStencilSurface,
    Ps4D3d9DeviceUpdateSurface,
    Ps4D3d9DeviceUpdateTexture,
    Ps4D3d9DeviceGetRenderTargetData,
    Ps4D3d9DeviceGetFrontBufferData,
    Ps4D3d9DeviceStretchRect,
    Ps4D3d9DeviceColorFill,
    Ps4D3d9DeviceCreateOffscreenPlainSurface,
    Ps4D3d9DeviceSetRenderTarget,
    Ps4D3d9DeviceGetRenderTarget,
    Ps4D3d9DeviceSetDepthStencil,
    Ps4D3d9DeviceGetDepthStencil,
    Ps4D3d9DeviceBeginScene,
    Ps4D3d9DeviceEndScene,
    Ps4D3d9DeviceClear,
    Ps4D3d9DeviceSetTransform,
    Ps4D3d9DeviceGetTransform,
    Ps4D3d9DeviceMultiplyTransform,
    Ps4D3d9DeviceSetViewport,
    Ps4D3d9DeviceGetViewport,
    Ps4D3d9DeviceSetMaterial,
    Ps4D3d9DeviceGetMaterial,
    Ps4D3d9DeviceSetLight,
    Ps4D3d9DeviceGetLight,
    Ps4D3d9DeviceLightEnable,
    Ps4D3d9DeviceGetLightEnable,
    Ps4D3d9DeviceSetClipPlane,
    Ps4D3d9DeviceGetClipPlane,
    Ps4D3d9DeviceSetRenderState,
    Ps4D3d9DeviceGetRenderState,
    Ps4D3d9DeviceCreateStateBlock,
    Ps4D3d9DeviceBeginStateBlock,
    Ps4D3d9DeviceEndStateBlock,
    Ps4D3d9DeviceSetClipStatus,
    Ps4D3d9DeviceGetClipStatus,
    Ps4D3d9DeviceGetTexture,
    Ps4D3d9DeviceSetTexture,
    Ps4D3d9DeviceGetTextureStageState,
    Ps4D3d9DeviceSetTextureStageState,
    Ps4D3d9DeviceGetSamplerState,
    Ps4D3d9DeviceSetSamplerState,
    Ps4D3d9DeviceValidateDevice,
    Ps4D3d9DeviceSetPaletteEntries,
    Ps4D3d9DeviceGetPaletteEntries,
    Ps4D3d9DeviceSetCurrentTexturePalette,
    Ps4D3d9DeviceGetCurrentTexturePalette,
    Ps4D3d9DeviceSetScissorRect,
    Ps4D3d9DeviceGetScissorRect,
    Ps4D3d9DeviceSetSoftwareVertexProcessing,
    Ps4D3d9DeviceGetSoftwareVertexProcessing,
    Ps4D3d9DeviceSetNPatchMode,
    Ps4D3d9DeviceGetNPatchMode,
    Ps4D3d9DeviceDrawPrimitive,
    Ps4D3d9DeviceDrawIndexedPrimitive,
    Ps4D3d9DeviceDrawPrimitiveUP,
    Ps4D3d9DeviceDrawIndexedPrimitiveUP,
    Ps4D3d9DeviceProcessVertices,
    Ps4D3d9DeviceCreateVertexDeclaration,
    Ps4D3d9DeviceSetVertexDeclaration,
    Ps4D3d9DeviceGetVertexDeclaration,
    Ps4D3d9DeviceSetFVF,
    Ps4D3d9DeviceGetFVF,
    Ps4D3d9DeviceCreateVertexShader,
    Ps4D3d9DeviceSetVertexShader,
    Ps4D3d9DeviceGetVertexShader,
    Ps4D3d9DeviceSetVertexShaderConstantF,
    Ps4D3d9DeviceGetVertexShaderConstantF,
    Ps4D3d9DeviceSetVertexShaderConstantI,
    Ps4D3d9DeviceGetVertexShaderConstantI,
    Ps4D3d9DeviceSetVertexShaderConstantB,
    Ps4D3d9DeviceGetVertexShaderConstantB,
    Ps4D3d9DeviceSetStreamSource,
    Ps4D3d9DeviceGetStreamSource,
    Ps4D3d9DeviceSetStreamSourceFreq,
    Ps4D3d9DeviceGetStreamSourceFreq,
    Ps4D3d9DeviceSetIndices,
    Ps4D3d9DeviceGetIndices,
    Ps4D3d9DeviceCreatePixelShader,
    Ps4D3d9DeviceSetPixelShader,
    Ps4D3d9DeviceGetPixelShader,
    Ps4D3d9DeviceSetPixelShaderConstantF,
    Ps4D3d9DeviceGetPixelShaderConstantF,
    Ps4D3d9DeviceSetPixelShaderConstantI,
    Ps4D3d9DeviceGetPixelShaderConstantI,
    Ps4D3d9DeviceSetPixelShaderConstantB,
    Ps4D3d9DeviceGetPixelShaderConstantB,
    Ps4D3d9DeviceDrawRectPatch,
    Ps4D3d9DeviceDrawTriPatch,
    Ps4D3d9DeviceDeletePatch,
    Ps4D3d9DeviceCreateQuery,
    Ps4D3d9DeviceSetConvolutionMonoKernel,
    Ps4D3d9DeviceComposeRects,
    Ps4D3d9DevicePresentEx,
    Ps4D3d9DeviceGetGPUThreadPriority,
    Ps4D3d9DeviceSetGPUThreadPriority,
    Ps4D3d9DeviceWaitForVBlank,
    Ps4D3d9DeviceCheckResourceResidency,
    Ps4D3d9DeviceSetMaximumFrameLatency,
    Ps4D3d9DeviceGetMaximumFrameLatency,
    Ps4D3d9DeviceCheckDeviceState,
    Ps4D3d9DeviceCreateRenderTargetEx,
    Ps4D3d9DeviceCreateOffscreenPlainSurfaceEx,
    Ps4D3d9DeviceCreateDepthStencilSurfaceEx,
    Ps4D3d9DeviceResetEx,
    Ps4D3d9DeviceGetDisplayModeEx
};

HRESULT WINAPI
Ps4D3d9CreateRuntime(PS4_D3D9_RUNTIME_CREATE_ARGS *Args)
{
    PS4_D3D9_RUNTIME *Runtime = NULL;
    D3DDDIARG_OPENADAPTER Open;
    D3DDDIARG_GETCAPS Caps;
    D3DKMT_QUERYADAPTERINFO IdQuery = {0};
    D3DKMT_QUERY_DEVICE_IDS DeviceIds = {0};
    HRESULT Hr;

    if (Args == NULL || Args->Size < sizeof(*Args) ||
        Args->AbiVersion != PS4_D3D9_RUNTIME_CREATE_VERSION ||
        Args->Out == NULL || Args->hAdapter == 0)
        return E_INVALIDARG;
    *Args->Out = NULL;
    Runtime = (PS4_D3D9_RUNTIME *)HeapAlloc(
        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Runtime));
    if (Runtime == NULL)
        return E_OUTOFMEMORY;
    Runtime->IDirect3D9Ex_iface.lpVtbl = &Ps4D3d9RuntimeVtbl;
    Runtime->References = 1;
    Runtime->Extended = Args->Extended;
    Runtime->UmdModule = Args->UmdModule;
    Runtime->hAdapter = Args->hAdapter;
    Runtime->AdapterLuid = Args->AdapterLuid;
    Runtime->VidPnSourceId = Args->VidPnSourceId;
    Runtime->AdapterCallbacks.pfnQueryAdapterInfoCb =
        Ps4D3d9QueryAdapterCallback;
    Runtime->AdapterCallbacks.pfnGetMultisampleMethodListCb =
        Ps4D3d9MultisampleCallback;

    ZeroMemory(&Open, sizeof(Open));
    Open.hAdapter = (HANDLE)(ULONG_PTR)Runtime->hAdapter;
    Open.Interface = PS4_D3D9_DDI_INTERFACE_VERSION;
    Open.Version = PS4_D3D9_DDI_INTERFACE_VERSION;
    Open.pAdapterCallbacks = &Runtime->AdapterCallbacks;
    Open.pAdapterFuncs = &Runtime->AdapterFuncs;
    Hr = OpenAdapter(&Open);
    if (FAILED(Hr))
        goto Fail;
    Runtime->DriverAdapter = (PS4_D3D9_ADAPTER *)Open.hAdapter;
    Runtime->DriverAdapter->AdapterLuid = Runtime->AdapterLuid;
    Runtime->DriverAdapter->VidPnSourceId = Runtime->VidPnSourceId;
    IdQuery.hAdapter = Runtime->hAdapter;
    IdQuery.Type = KMTQAITYPE_PHYSICALADAPTERDEVICEIDS;
    IdQuery.pPrivateDriverData = &DeviceIds;
    IdQuery.PrivateDriverDataSize = sizeof(DeviceIds);
    if (D3DKMTQueryAdapterInfo(&IdQuery) < 0 ||
        !Ps4D3d9DeviceIdSupported(
            DeviceIds.DeviceIds.VendorID,
            DeviceIds.DeviceIds.DeviceID))
    {
        Hr = D3DERR_NOTAVAILABLE;
        goto FailAdapter;
    }
    Runtime->DriverAdapter->PciVendorId = DeviceIds.DeviceIds.VendorID;
    Runtime->DriverAdapter->PciDeviceId = DeviceIds.DeviceIds.DeviceID;
    if (Runtime->AdapterFuncs.pfnGetCaps == NULL ||
        Runtime->AdapterFuncs.pfnCreateDevice == NULL ||
        Runtime->AdapterFuncs.pfnCloseAdapter == NULL)
    {
        Hr = E_NOINTERFACE;
        goto FailAdapter;
    }
    ZeroMemory(&Caps, sizeof(Caps));
    Caps.Type = D3DDDICAPS_GETD3D9CAPS;
    Caps.pData = &Runtime->Caps;
    Caps.DataSize = sizeof(Runtime->Caps);
    Hr = Runtime->AdapterFuncs.pfnGetCaps(
        (HANDLE)Runtime->DriverAdapter, &Caps);
    if (FAILED(Hr))
        goto FailAdapter;
    *Args->Out = &Runtime->IDirect3D9Ex_iface;
    return S_OK;

FailAdapter:
    if (Runtime->AdapterFuncs.pfnCloseAdapter != NULL &&
        Runtime->DriverAdapter != NULL)
        (VOID)Runtime->AdapterFuncs.pfnCloseAdapter(
            (HANDLE)Runtime->DriverAdapter);
Fail:
    HeapFree(GetProcessHeap(), 0, Runtime);
    return Hr;
}
