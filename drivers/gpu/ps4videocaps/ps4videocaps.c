/*
 * PROJECT:     LiberNT PS4 video diagnostics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Report PS4 UVD, D3D11 Video and Media Foundation capabilities
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#define COBJMACROS
#define INITGUID
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <d3d9.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3d12video.h>
#include <dxva2api.h>
#include <mfapi.h>
#include <mfidl.h>
#include <ps4/ps4kmt.h>
#include <stdarg.h>
#include <stdio.h>

static const GUID VideoCapsNullGuid = {};
static FILE *VideoCapsLog;

static VOID
VideoCapsPrint(
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...)
{
    va_list Arguments, LogArguments;

    va_start(Arguments, Format);
    va_copy(LogArguments, Arguments);
    vprintf(Format, Arguments);
    if (VideoCapsLog)
    {
        vfprintf(VideoCapsLog, Format, LogArguments);
        fflush(VideoCapsLog);
    }
    va_end(LogArguments);
    va_end(Arguments);
}

static HRESULT
VideoCapsD3D11(
    _In_ D3D_FEATURE_LEVEL Level)
{
    D3D11_VIDEO_DECODER_DESC Desc = {
        .Guid = D3D11_DECODER_PROFILE_H264_VLD_NOFGT,
        .SampleWidth = 1920,
        .SampleHeight = 1080,
        .OutputFormat = DXGI_FORMAT_NV12
    };
    D3D11_VIDEO_DECODER_CONFIG Config;
    D3D_FEATURE_LEVEL Actual = D3D_FEATURE_LEVEL_9_1;
    ID3D11VideoDevice *Video;
    ID3D11VideoDevice1 *Video1;
    ID3D11DeviceContext *Context;
    ID3D11Device *Device;
    HRESULT Hr;
    UINT Count, Index, Caps;

    Hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &Level, 1,
                           D3D11_SDK_VERSION, &Device, &Actual,
                           &Context);
    VideoCapsPrint("VIDEO_D3D11_CREATE hr=0x%08lx feature=0x%x\n",
           (ULONG)Hr, (UINT)Actual);
    if (FAILED(Hr))
        return Hr;

    Hr = ID3D11Device_QueryInterface(Device, &IID_ID3D11VideoDevice,
                                     (void **)&Video);
    VideoCapsPrint("VIDEO_D3D11_INTERFACE version=0 hr=0x%08lx\n", (ULONG)Hr);
    if (SUCCEEDED(Hr))
    {
        Count = ID3D11VideoDevice_GetVideoDecoderProfileCount(Video);
        VideoCapsPrint("VIDEO_D3D11_PROFILE_COUNT count=%u\n", Count);
        for (Index = 0; Index < Count; ++Index)
        {
            GUID Profile = {0};
            BOOL Nv12 = FALSE;
            UINT ConfigCount = 0;
            Hr = ID3D11VideoDevice_GetVideoDecoderProfile(Video, Index, &Profile);
            if (SUCCEEDED(Hr))
                Hr = ID3D11VideoDevice_CheckVideoDecoderFormat(Video, &Profile,
                        DXGI_FORMAT_NV12, &Nv12);
            if (SUCCEEDED(Hr))
                Desc.Guid = Profile;
            if (SUCCEEDED(Hr))
                Hr = ID3D11VideoDevice_GetVideoDecoderConfigCount(Video, &Desc, &ConfigCount);
            VideoCapsPrint("VIDEO_D3D11_PROFILE index=%u nv12=%u configs=%u hr=0x%08lx "
                   "guid=%08lx-%04x-%04x-%02x%02x%02x%02x%02x%02x%02x%02x\n",
                   Index, (UINT)Nv12, ConfigCount, (ULONG)Hr,
                   Profile.Data1, Profile.Data2, Profile.Data3,
                   Profile.Data4[0], Profile.Data4[1], Profile.Data4[2], Profile.Data4[3],
                   Profile.Data4[4], Profile.Data4[5], Profile.Data4[6], Profile.Data4[7]);
        }
        ID3D11VideoDevice_Release(Video);
    }

    Hr = ID3D11Device_QueryInterface(Device, &IID_ID3D11VideoDevice1,
                                     (void **)&Video1);
    VideoCapsPrint("VIDEO_D3D11_INTERFACE version=1 hr=0x%08lx\n", (ULONG)Hr);
    if (SUCCEEDED(Hr))
    {
        DXGI_RATIONAL Framerate = {30, 1};
        Caps = 0;
        Hr = ID3D11VideoDevice1_GetVideoDecoderCaps(Video1, &Desc.Guid, Desc.SampleWidth,
                Desc.SampleHeight, &Framerate, 0, &VideoCapsNullGuid, &Caps);
        VideoCapsPrint("VIDEO_D3D11_DECODER_CAPS caps=0x%08x hr=0x%08lx\n", Caps, (ULONG)Hr);
        ID3D11VideoDevice1_Release(Video1);
    }

    ID3D11DeviceContext_Release(Context);
    ID3D11Device_Release(Device);
    return S_OK;
}

static VOID
VideoCapsDxva2(VOID)
{
    D3DPRESENT_PARAMETERS Present = {
        .BackBufferWidth = 1,
        .BackBufferHeight = 1,
        .BackBufferFormat = D3DFMT_X8R8G8B8,
        .BackBufferCount = 1,
        .SwapEffect = D3DSWAPEFFECT_DISCARD,
        .hDeviceWindow = GetDesktopWindow(),
        .Windowed = TRUE,
        .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE
    };
    IDirectXVideoDecoderService *Service = NULL;
    IDirect3DDeviceManager9 *Manager = NULL;
    IDirect3DDevice9 *Device = NULL;
    IDirect3D9 *D3d = NULL;
    GUID *Profiles = NULL;
    HANDLE Handle = NULL;
    UINT Count = 0, Token = 0;
    HRESULT Hr;

    D3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!D3d)
    {
        VideoCapsPrint("VIDEO_DXVA2_CREATE hr=0x%08lx\n", (ULONG)D3DERR_NOTAVAILABLE);
        return;
    }
    Hr = IDirect3D9_CreateDevice(D3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                                  GetDesktopWindow(),
                                  D3DCREATE_HARDWARE_VERTEXPROCESSING |
                                  D3DCREATE_FPU_PRESERVE, &Present, &Device);
    if (FAILED(Hr))
        Hr = IDirect3D9_CreateDevice(D3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                                     GetDesktopWindow(),
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING |
                                     D3DCREATE_FPU_PRESERVE, &Present, &Device);
    if (FAILED(Hr))
        goto Done;
    if (FAILED(Hr = DXVA2CreateDirect3DDeviceManager9(&Token, &Manager)))
        goto Done;
    if (FAILED(Hr = IDirect3DDeviceManager9_ResetDevice(Manager, Device, Token)))
        goto Done;
    if (FAILED(Hr = IDirect3DDeviceManager9_OpenDeviceHandle(Manager, &Handle)))
        goto Done;
    if (FAILED(Hr = IDirect3DDeviceManager9_GetVideoService(Manager, Handle,
            &IID_IDirectXVideoDecoderService, (void **)&Service)))
        goto Done;
    Hr = IDirectXVideoDecoderService_GetDecoderDeviceGuids(Service, &Count, &Profiles);
    VideoCapsPrint("VIDEO_DXVA2_PROFILES count=%u hr=0x%08lx\n", Count, (ULONG)Hr);

Done:
    VideoCapsPrint("VIDEO_DXVA2_CREATE hr=0x%08lx\n", (ULONG)Hr);
    if (Profiles)
        CoTaskMemFree(Profiles);
    if (Service)
        IDirectXVideoDecoderService_Release(Service);
    if (Handle && Manager)
        IDirect3DDeviceManager9_CloseDeviceHandle(Manager, Handle);
    if (Manager)
        IDirect3DDeviceManager9_Release(Manager);
    if (Device)
        IDirect3DDevice9_Release(Device);
    IDirect3D9_Release(D3d);
}

static VOID
VideoCapsMf(VOID)
{
    MFT_REGISTER_TYPE_INFO Input = {
        .guidMajorType = MFMediaType_Video,
        .guidSubtype = MFVideoFormat_H264
    };
    MFT_REGISTER_TYPE_INFO Output = {
        .guidMajorType = MFMediaType_Video,
        .guidSubtype = MFVideoFormat_NV12
    };
    IMFActivate **Activates = NULL;
    UINT Count = 0, Index, Aware = 0;
    HRESULT Hr;

    Hr = MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_ALL,
                   &Input, &Output, &Activates, &Count);
    VideoCapsPrint("VIDEO_MF_DECODER_COUNT count=%u hr=0x%08lx\n", Count, (ULONG)Hr);
    if (FAILED(Hr))
        return;
    for (Index = 0; Index < Count; ++Index)
    {
        IMFTransform *Transform = NULL;
        WCHAR Name[128] = L"";
        Aware = 0;
        IMFActivate_GetString(Activates[Index], &MFT_FRIENDLY_NAME_Attribute,
                              Name, ARRAYSIZE(Name), NULL);
        Hr = IMFActivate_ActivateObject(Activates[Index],
                                        &IID_IMFTransform, (void **)&Transform);
        if (SUCCEEDED(Hr))
        {
            IMFAttributes_GetUINT32((IMFAttributes *)Transform,
                                    &MF_SA_D3D11_AWARE, &Aware);
            IMFTransform_Release(Transform);
        }
        VideoCapsPrint("VIDEO_MF_DECODER index=%u d3d11_aware=%u hr=0x%08lx name=%S\n",
               Index, Aware, (ULONG)Hr, Name);
        IMFActivate_Release(Activates[Index]);
    }
    CoTaskMemFree(Activates);
}

static VOID
VideoCapsD3D12(VOID)
{
    D3D12_FEATURE_DATA_VIDEO_DECODE_PROFILE_COUNT Profiles = {0};
    ID3D12VideoDevice *Video = NULL;
    ID3D12Device *Device = NULL;
    HRESULT Hr;

    Hr = D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0,
                           &IID_ID3D12Device, (void **)&Device);
    VideoCapsPrint("VIDEO_D3D12_CREATE hr=0x%08lx\n", (ULONG)Hr);
    if (FAILED(Hr))
        return;
    Hr = ID3D12Device_QueryInterface(Device, &IID_ID3D12VideoDevice,
                                     (void **)&Video);
    VideoCapsPrint("VIDEO_D3D12_INTERFACE hr=0x%08lx\n", (ULONG)Hr);
    if (SUCCEEDED(Hr))
    {
        Hr = ID3D12VideoDevice_CheckFeatureSupport(Video,
                D3D12_FEATURE_VIDEO_DECODE_PROFILE_COUNT,
                &Profiles, sizeof(Profiles));
        VideoCapsPrint("VIDEO_D3D12_PROFILE_COUNT count=%u hr=0x%08lx\n",
               Profiles.ProfileCount, (ULONG)Hr);
        ID3D12VideoDevice_Release(Video);
    }
    ID3D12Device_Release(Device);
}

int
main(int argc, char **argv)
{
    PS4GPU_ESCAPE_QUERY_VIDEO_CAPS Video = {0};
    PS4GPU_ESCAPE_QUERY_INFO Info = {0};
    PPS4KMT_DEVICE Device = NULL;
    LONG Status;
    HRESULT Hr;

    VideoCapsLog = fopen("ps4videocaps.log", "w");
    if (argc == 2 && !_stricmp(argv[1], "--probe-mft-load"))
    {
        static const WCHAR *const Libraries[] =
            {L"avutil-60.dll", L"swresample-6.dll", L"avcodec-62.dll", L"msmpeg2vdec.dll"};
        for (UINT Index = 0; Index < ARRAYSIZE(Libraries); ++Index)
        {
            HMODULE Module = LoadLibraryW(Libraries[Index]);
            VideoCapsPrint("VIDEO_MFT_LOAD name=%S module=%p error=%lu\n",
                           Libraries[Index], Module, Module ? 0UL : GetLastError());
            if (Module)
                FreeLibrary(Module);
        }
        if (VideoCapsLog)
            fclose(VideoCapsLog);
        return 0;
    }
    if (argc == 2 && !_stricmp(argv[1], "--probe-mft-com"))
    {
        static const GUID H264Mft =
            {0x62ce7e72, 0x4c71, 0x4d20, {0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d}};
        typedef HRESULT (WINAPI *GET_CLASS_OBJECT)(REFCLSID, REFIID, void **);
        static const WCHAR *const Runtime[] =
            {L"avutil-60.dll", L"swresample-6.dll", L"avcodec-62.dll"};
        HMODULE RuntimeModules[ARRAYSIZE(Runtime)] = {};
        for (UINT Index = 0; Index < ARRAYSIZE(Runtime); ++Index)
            RuntimeModules[Index] = LoadLibraryW(Runtime[Index]);
        HMODULE Module = LoadLibraryW(L"msmpeg2vdec.dll");
        GET_CLASS_OBJECT GetClass = Module ?
            (GET_CLASS_OBJECT)GetProcAddress(Module, "DllGetClassObject") : NULL;
        IClassFactory *Factory = NULL;
        IMFTransform *Transform = NULL;
        HRESULT FactoryHr = !Module ? HRESULT_FROM_WIN32(GetLastError()) :
            !GetClass ? E_NOINTERFACE :
            GetClass(&H264Mft, &IID_IClassFactory, (void **)&Factory);
        HRESULT TransformHr = FAILED(FactoryHr) ? FactoryHr :
            IClassFactory_CreateInstance(Factory, NULL, &IID_IMFTransform, (void **)&Transform);
        UINT D3d11Aware = 0;
        HRESULT AttributeHr = Transform ? IMFAttributes_GetUINT32(
            (IMFAttributes *)Transform, &MF_SA_D3D11_AWARE, &D3d11Aware) : TransformHr;
        VideoCapsPrint("VIDEO_MFT_COM class=%p factory=0x%08lx transform=0x%08lx "
                       "d3d11_aware=%u attribute=0x%08lx object=%p\n",
                       Module, (ULONG)FactoryHr, (ULONG)TransformHr, D3d11Aware,
                       (ULONG)AttributeHr, Transform);
        if (Transform)
            IMFTransform_Release(Transform);
        if (Factory)
            IClassFactory_Release(Factory);
        if (Module)
            FreeLibrary(Module);
        for (UINT Index = ARRAYSIZE(RuntimeModules); Index; --Index)
            if (RuntimeModules[Index - 1])
                FreeLibrary(RuntimeModules[Index - 1]);
        if (VideoCapsLog)
            fclose(VideoCapsLog);
        return FAILED(TransformHr) || FAILED(AttributeHr) || !D3d11Aware;
    }
    if (argc == 2 && (!_stricmp(argv[1], "--register-mft") ||
                      !_stricmp(argv[1], "--unregister-mft")))
    {
        typedef HRESULT (WINAPI *REGISTER_MFT)(void);
        const BOOL Register = !_stricmp(argv[1], "--register-mft");
        HMODULE Module = LoadLibraryW(L"msmpeg2vdec.dll");
        REGISTER_MFT Entry = Module ?
            (REGISTER_MFT)GetProcAddress(Module, Register ?
                "DllRegisterServer" : "DllUnregisterServer") : NULL;
        Hr = !Module ? HRESULT_FROM_WIN32(GetLastError()) :
            !Entry ? E_NOINTERFACE : Entry();
        VideoCapsPrint("VIDEO_MFT_REGISTRATION action=%s module=%p hr=0x%08lx\n",
                       Register ? "register" : "unregister", Module, (ULONG)Hr);
        if (Module)
            FreeLibrary(Module);
        if (VideoCapsLog)
            fclose(VideoCapsLog);
        return FAILED(Hr);
    }
    Hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    VideoCapsPrint("VIDEO_MF_STARTUP hr=0x%08lx\n", (ULONG)Hr);
    if (SUCCEEDED(Hr))
        CoInitializeEx(NULL, COINIT_MULTITHREADED);

    Status = Ps4KmtOpen(&Device);
    VideoCapsPrint("VIDEO_KMD_OPEN status=0x%08lx\n", (ULONG)Status);
    if (Status == STATUS_SUCCESS)
    {
        Status = Ps4KmtQueryVideoCaps(Device, &Video);
        VideoCapsPrint("VIDEO_KMD_CAPS status=0x%08lx codecs=0x%08lx formats=0x%08lx "
               "max=%lux%lu active=%lu/%lu dma=%lu state=0x%08lx firmware=0x%08lx "
               "dpb1080=%lu bitstream=%lu\n",
               (ULONG)Status, Video.CodecCaps, Video.FormatCaps,
               Video.MaxWidth, Video.MaxHeight, Video.ActiveSessions,
               Video.MaxActiveSessions, Video.DmaState, Video.StateFlags,
               Video.FirmwareVersion, Video.DpbBytes1080p, Video.MaxBitstreamBytes);
        Status = Ps4KmtQueryInfo(Device, &Info);
        VideoCapsPrint("VIDEO_KMD_ADAPTER status=0x%08lx pci=%04x:%04x caps=0x%08lx vram=%I64u\n",
               (ULONG)Status, Info.PciVendorId, Info.PciDeviceId,
               Info.Caps, Info.VramTotalBytes);
        Ps4KmtClose(Device);
    }

    VideoCapsD3D11(D3D_FEATURE_LEVEL_11_0);
    VideoCapsD3D12();
    VideoCapsDxva2();
    if (SUCCEEDED(Hr))
        VideoCapsMf();

    if (SUCCEEDED(Hr))
    {
        MFShutdown();
        CoUninitialize();
    }
    if (VideoCapsLog)
        fclose(VideoCapsLog);
    return 0;
}
