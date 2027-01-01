/*
 * PROJECT:     PS4OpenNT Direct3D 11 hardware tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Show and arm the driver paths that wait for console evidence
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * ps4gpu.sys reads these REG_DWORD values from its driver key when the adapter
 * starts. All but the last seven run a probe on the GPU, and the path opens only
 * after the probe passed. The driver turns the values that are off by default, and
 * those of the MSAA, predicate and statistics probes, off while their probe runs, so
 * that a hang happens only once. Do not add a value of a
 * probe without that protection, or GfxMsaaArrayRtvProbe, which stalled the GPU. Nor
 * GfxResourceMinLodTest: it changes the shaders of every process, DWM included.
 */
#include "test.h"
#include <dxgi.h>
#include <d3dkmthk.h>
#include <ps4/ps4gpu_uapi.h>

const char *const GateNames[GATE_COUNT] =
{
    "point-gs", "geometry-gs", "so", "so-slots", "draw-auto", "gs-so", "so-stats", "srv-ext",
    "tess", "fl11", "tess-gs", "predicate", "ps-uav", "compute", "msaa", "msaa-depth",
    "statistics", "scratch", "msaa-formats", "texture-formats",
    "msaa-opaque", "depth-mips", "min-lod", "msaa-targets",
};

/* In the order of the probes: a failed one keeps the later ones closed. */
static const struct
{
    const char *Name;
    bool DefaultOn;
    bool KeepZero;      /* 0 is how the driver remembers that this default-on probe hung. */
} GateValues[] =
{
    {"GfxMsaaResolveProbe", true, true}, {"GfxMsaaRasterProbe", true}, {"GfxMsaaDepthProbe", true},
    {"GfxMsaaFmaskProbe", false}, {"GfxMsaaSrgbResolveProbe", true, true}, {"GfxMsaaDepthSrvProbe", true, true},
    {"GfxMsaaD16SrvProbe", true, true}, {"GfxMsaaD32S8SrvsProbe", true, true}, {"GfxMsaaIntegerClearProbe", true, true},
    {"GfxMsaaFormatsProbe", true, true}, {"GfxMsaaOpaqueFormatsProbe", true, true},
    {"GfxVsSoDxbcProbe", true}, {"GfxSoSlotsProbe", true}, {"GfxDrawAutoProbe", true},
    {"GfxTimestampProbe", false}, /* Also takes timestamps from the GPU clock. */
    {"GfxConditionalExecProbe", true, true}, {"GfxPipelineStatsProbe", true, true},
    {"GfxPointGsProbe", true}, {"GfxGeometryGsProbe", true}, {"GfxGsSoProbe", true},
    {"GfxSoStatsProbe", true}, {"GfxTessProbe", false}, {"GfxTessGsProbe", false},
    {"GfxExperimentalSrvExt", true}, {"GfxFeatureLevel11Test", false},
    {"GfxExperimentalPsUavs", true}, {"GfxShaderScratch", true},
    {"GfxTextureFormats", true}, {"GfxDepthMips", true},
    {"GfxExperimentalMsaaTargets", true},
};

static const char ClassKey[] =
    "SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E968-E325-11CE-BFC1-08002BE10318}";
static const char RunOnceKey[] = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\RunOnce";
static const char RunOnceName[] = "ps4d3d11test";

UINT GpuTimestampHz;
bool KnowsGpuTimestampHz;

static bool AskAdapter(HMODULE Gdi32, D3DKMT_HANDLE Adapter, UINT *Gates)
{
    typedef NTSTATUS (APIENTRY *ESCAPE)(const D3DKMT_ESCAPE *);
    typedef NTSTATUS (APIENTRY *QUERY)(const D3DKMT_QUERYADAPTERINFO *);
    typedef NTSTATUS (APIENTRY *CREATE)(D3DKMT_CREATEDEVICE *);
    typedef NTSTATUS (APIENTRY *DESTROY)(const D3DKMT_DESTROYDEVICE *);
    ESCAPE Escape = (ESCAPE)(void *)GetProcAddress(Gdi32, "D3DKMTEscape");
    QUERY Query = (QUERY)(void *)GetProcAddress(Gdi32, "D3DKMTQueryAdapterInfo");
    CREATE Create = (CREATE)(void *)GetProcAddress(Gdi32, "D3DKMTCreateDevice");
    DESTROY Destroy = (DESTROY)(void *)GetProcAddress(Gdi32, "D3DKMTDestroyDevice");
    static const struct
    {
        ULONG Bit;
        UINT Gate;
    } InfoBits[] =
    {
        {PS4GPU_INFO_PRIVATE_POINT_GS, GATE_POINT_GS},
        {PS4GPU_INFO_PRIVATE_GEOMETRY_GS, GATE_GEOMETRY_GS},
        {PS4GPU_INFO_PRIVATE_SO_SLOT0, GATE_SO},
        {PS4GPU_INFO_PRIVATE_SO_SLOTS, GATE_SO_SLOTS},
        {PS4GPU_INFO_PREDICATED_DRAW_DISPATCH, GATE_PREDICATE},
        {PS4GPU_INFO_MSAA_RGBA8, GATE_MSAA},
        {PS4GPU_INFO_MSAA_DEPTH, GATE_MSAA_DEPTH},
    }, FeatureBits[] =
    {
        {PS4GPU_UMD_FEATURE_DRAW_AUTO, GATE_DRAW_AUTO},
        {PS4GPU_UMD_FEATURE_GS_SO, GATE_GS_SO},
        {PS4GPU_UMD_FEATURE_SO_STATS, GATE_SO_STATS},
        {PS4GPU_UMD_FEATURE_EXPERIMENTAL_SRV_EXT, GATE_SRV_EXT},
        {PS4GPU_UMD_FEATURE_TESS, GATE_TESS},
        {PS4GPU_UMD_FEATURE_FL11_TEST, GATE_FL11},
        {PS4GPU_UMD_FEATURE_TESS_GS, GATE_TESS_GS},
        {PS4GPU_UMD_FEATURE_SHADER_SCRATCH, GATE_SCRATCH},
        {PS4GPU_UMD_FEATURE_MSAA_FORMATS, GATE_MSAA_FORMATS},
        {PS4GPU_UMD_FEATURE_TEXTURE_FORMATS, GATE_TEXTURE_FORMATS},
        {PS4GPU_UMD_FEATURE_MSAA_OPAQUE_FORMATS, GATE_MSAA_OPAQUE},
        {PS4GPU_UMD_FEATURE_DEPTH_MIPS, GATE_DEPTH_MIPS},
        {PS4GPU_UMD_FEATURE_PS_UAVS, GATE_PS_UAV},
        {PS4GPU_UMD_FEATURE_MSAA_TARGETS, GATE_MSAA_TARGETS},
    };
    static const struct
    {
        ULONG Bit;
        UINT Gate;
    } CapBits[] =
    {
        {PS4GPU_CAP_COMPUTE_TEST_OK, GATE_COMPUTE},
        {PS4GPU_CAP_GFX3D_PIPELINE_STATS, GATE_STATISTICS},
        {PS4GPU_CAP_GFX3D_RESOURCE_MINLOD, GATE_MIN_LOD},
    };
    static PS4GPU_ESCAPE_QUERY_INFO Info;
    PS4GPU_UMD_PRIVATE_INFO Private = {};
    D3DKMT_CREATEDEVICE Device = {};
    D3DKMT_ESCAPE Call = {};
    D3DKMT_QUERYADAPTERINFO Ask = {};
    NTSTATUS Status;

    if (!Escape || !Query || !Create || !Destroy)
        return false;
    Device.hAdapter = Adapter;
    if (Create(&Device) < 0)
        return false;
    memset(&Info, 0, sizeof(Info));
    Info.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Info.Header.Op = PS4GPU_ESCAPE_OP_QUERY_INFO;
    Info.Header.Size = sizeof(Info);
    Info.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Info.Header.Status = -1;
    Call.hAdapter = Adapter;
    Call.hDevice = Device.hDevice;
    Call.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Call.pPrivateDriverData = &Info;
    Call.PrivateDriverDataSize = sizeof(Info);
    Status = Escape(&Call);
    D3DKMT_DESTROYDEVICE Gone = {};
    Gone.hDevice = Device.hDevice;
    Destroy(&Gone);
    if (Status < 0 || Info.Header.Status != 0)
        return false;

    GpuTimestampHz = Info.ExperimentalTimestampHz;
    KnowsGpuTimestampHz = true;
    *Gates = 0;
    for (UINT i = 0; i < ARRAYSIZE(InfoBits); ++i)
        if (Info.Header.Reserved & InfoBits[i].Bit)
            *Gates |= InfoBits[i].Gate;
    for (UINT i = 0; i < ARRAYSIZE(CapBits); ++i)
        if (Info.Caps & CapBits[i].Bit)
            *Gates |= CapBits[i].Gate;
    Ask.hAdapter = Adapter;
    Ask.Type = KMTQAITYPE_UMDRIVERPRIVATE;
    Ask.pPrivateDriverData = &Private;
    Ask.PrivateDriverDataSize = sizeof(Private);
    if (Query(&Ask) >= 0 && Private.Magic == PS4GPU_UMD_PRIVATE_MAGIC)
        for (UINT i = 0; i < ARRAYSIZE(FeatureBits); ++i)
            if (Private.Features & FeatureBits[i].Bit)
                *Gates |= FeatureBits[i].Gate;
    return true;
}

static bool AdapterLuid(ID3D11Device *Device, LUID *Luid)
{
    IDXGIDevice *Dxgi = NULL;
    IDXGIAdapter *Adapter = NULL;
    DXGI_ADAPTER_DESC Desc;
    bool Result = false;

    if (FAILED(Device->QueryInterface(__uuidof(IDXGIDevice), (void **)&Dxgi)))
        return false;
    if (SUCCEEDED(Dxgi->GetAdapter(&Adapter)))
    {
        Result = SUCCEEDED(Adapter->GetDesc(&Desc));
        *Luid = Desc.AdapterLuid;
        Adapter->Release();
    }
    Dxgi->Release();
    return Result;
}

bool QueryGates(ID3D11Device *Device, UINT *Gates)
{
    typedef NTSTATUS (APIENTRY *OPEN)(D3DKMT_OPENADAPTERFROMLUID *);
    typedef NTSTATUS (APIENTRY *CLOSE)(const D3DKMT_CLOSEADAPTER *);
    HMODULE Gdi32 = LoadLibraryA("gdi32.dll");
    OPEN Open = Gdi32 ? (OPEN)(void *)GetProcAddress(Gdi32, "D3DKMTOpenAdapterFromLuid") : NULL;
    CLOSE Close = Gdi32 ? (CLOSE)(void *)GetProcAddress(Gdi32, "D3DKMTCloseAdapter") : NULL;
    D3DKMT_OPENADAPTERFROMLUID Adapter = {};
    D3DKMT_CLOSEADAPTER Closed = {};
    bool Result;

    if (!Open || !Close || !AdapterLuid(Device, &Adapter.AdapterLuid) || Open(&Adapter) < 0)
        return false;
    Result = AskAdapter(Gdi32, Adapter.hAdapter, Gates);
    Closed.hAdapter = Adapter.hAdapter;
    Close(&Closed);
    return Result;
}

/* Find the instance whose user-mode driver is ours. */
static LONG OpenDriverKey(REGSAM Access, HKEY *Key, char *Path, size_t Size)
{
    for (UINT i = 0; i < 64; ++i)
    {
        char Drivers[256] = {};
        DWORD Bytes = sizeof(Drivers) - 1;
        LONG Error;

        _snprintf(Path, Size - 1, "%s\\%04u", ClassKey, i);
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, Key) != ERROR_SUCCESS)
            continue;
        Error = RegQueryValueExA(*Key, "UserModeDriverName", NULL, NULL, (BYTE *)Drivers, &Bytes);
        RegCloseKey(*Key);
        if (Error == ERROR_SUCCESS && strstr(Drivers, "ps4d3d9.dll"))
            return RegOpenKeyExA(HKEY_LOCAL_MACHINE, Path, 0, Access, Key);
    }
    return ERROR_FILE_NOT_FOUND;
}

static LONG SetRunOnce(bool Set)
{
    char Command[MAX_PATH + 32] = "\"";
    HKEY Key;
    LONG Error = RegOpenKeyExA(HKEY_LOCAL_MACHINE, RunOnceKey, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &Key);

    if (Error != ERROR_SUCCESS)
        return Error;
    if (Set)
    {
        GetModuleFileNameA(NULL, Command + 1, MAX_PATH);
        strcat(Command, "\" -gates off");
        Error = RegSetValueExA(Key, RunOnceName, 0, REG_SZ, (const BYTE *)Command, strlen(Command) + 1);
    }
    else
        RegDeleteValueA(Key, RunOnceName);
    RegCloseKey(Key);
    return Error;
}

int GateCommand(const char *Argument)
{
    const bool On = Argument && !strcmp(Argument, "on");
    char Path[256] = {};
    HKEY Key;
    LONG Error = OpenDriverKey(Argument ? KEY_QUERY_VALUE | KEY_SET_VALUE : KEY_QUERY_VALUE,
                               &Key, Path, sizeof(Path));

    if (Error != ERROR_SUCCESS)
    {
        Print(Error == ERROR_ACCESS_DENIED ? "Access denied: run this as administrator" :
              "No PS4 display driver in the registry (error %ld)", Error);
        return 2;
    }
    Print("Driver key: HKLM\\%s", Path);
    /* Without the cleanup command nothing is armed, so a boot cannot repeat. */
    if (On && (Error = SetRunOnce(true)) != ERROR_SUCCESS)
    {
        Print("Cannot write RunOnce (error %ld); nothing changed", Error);
        RegCloseKey(Key);
        return 2;
    }
    for (UINT i = 0; i < ARRAYSIZE(GateValues); ++i)
    {
        DWORD Value = 1, Bytes = sizeof(Value);

        Error = ERROR_SUCCESS;
        if (On)
            Error = RegSetValueExA(Key, GateValues[i].Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
        else if (Argument)
        {
            if (!GateValues[i].KeepZero ||
                RegQueryValueExA(Key, GateValues[i].Name, NULL, NULL, (BYTE *)&Value, &Bytes) != ERROR_SUCCESS ||
                Value != 0)
                Error = RegDeleteValueA(Key, GateValues[i].Name);
            if (Error == ERROR_FILE_NOT_FOUND)
                Error = ERROR_SUCCESS;
        }
        if (Error != ERROR_SUCCESS)
            Print("  %s: error %ld", GateValues[i].Name, Error);
        Value = 0;
        Bytes = sizeof(Value);
        if (RegQueryValueExA(Key, GateValues[i].Name, NULL, NULL, (BYTE *)&Value, &Bytes) == ERROR_FILE_NOT_FOUND)
            Print("  %s not set (the driver default applies: %s)", GateValues[i].Name,
                  GateValues[i].DefaultOn ? "on" : "off");
        else
            Print("  %s = %lu", GateValues[i].Name, Value);
    }
    RegFlushKey(Key);
    RegCloseKey(Key);
    if (On)
        Print("Armed for the next boot. Restart, then run ps4d3d11test. The values are removed at the next\r\n"
              "logon; 'ps4d3d11test -gates off' removes them now.");
    else if (Argument)
    {
        SetRunOnce(false);
        Print("Removed. The running driver keeps its state until the next restart.");
    }
    return 0;
}
