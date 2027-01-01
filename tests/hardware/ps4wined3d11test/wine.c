/*
 * PROJECT:     PS4OpenNT run of Wine's Direct3D 11 tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Runs one test of Wine's d3d11.c, which the LiberNT SDK brings
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 *
 * d3d11.c and wine/test.h are under the GNU LGPL 2.1 or later. Their tests are static functions,
 * so this file includes them.
 */
/* As in LiberNT's build of these tests. */
#define __WINESRC__
#define USE_WINE_TODOS
#define WINETEST_USE_DBG_SPRINTF
#define WINETEST_WAIT_CHILD_PROCESS_INFO
#define COBJMACROS
#include <initguid.h>
#include <d3d11_4.h>
#include <stdio.h>

/* Wine's helper falls back to a software device, and then the tests would pass without the PS4
 * driver. Its headers are included above, because this name must not change in them. */
static HRESULT WINAPI CreateHardwareDevice(IDXGIAdapter *Adapter, D3D_DRIVER_TYPE Type, HMODULE Software,
        UINT Flags, const D3D_FEATURE_LEVEL *Levels, UINT LevelCount, UINT Version, ID3D11Device **Device,
        D3D_FEATURE_LEVEL *Level, ID3D11DeviceContext **Context)
{
    if (Type == D3D_DRIVER_TYPE_WARP || Type == D3D_DRIVER_TYPE_REFERENCE)
        return DXGI_ERROR_UNSUPPORTED;
    return D3D11CreateDevice(Adapter, Type, Software, Flags, Levels, LevelCount, Version, Device, Level, Context);
}
#define D3D11CreateDevice CreateHardwareDevice

/* The functions of wine/test.h, which LiberNT builds in a second file. */
#define STANDALONE
#define main WineMain
#include "d3d11.c"
#undef main
#undef trace
#undef skip

#include "wine.h"

#define CASE(Name, IsDefault, Queue) {#Name, IsDefault},
const WINE_TEST WineTests[] =
{
#include "wine-cases.h"
};
#undef CASE
const unsigned int WineTestCount = ARRAYSIZE(WineTests);

static void Prepare(int argc, char **argv, const char *Name)
{
    static struct test Current;

    setvbuf(stdout, NULL, _IONBF, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(exc_filter);
    winetest_argc = argc;
    winetest_argv = argv;
    Current.name = Name;
    current_test = &Current;
    tls_index = TlsAlloc();
    use_mt = FALSE;
}

int RunWineTest(int argc, char **argv, const char *Name, WINE_RESULT *Result)
{
    Prepare(argc, argv, Name);
#define CASE(Test, IsDefault, Queue) if (!strcmp(Name, #Test)) Queue;
#include "wine-cases.h"
#undef CASE
    if (!mt_test_count)
        return 0;
    run_queued_tests();
    Result->Good = winetest_successes + winetest_todo_successes;
    Result->Bad = winetest_failures + winetest_todo_failures;
    Result->Skips = winetest_skipped + winetest_muted_skipped;
    return 1;
}

int RunWineChild(int argc, char **argv)
{
    Prepare(argc, argv, "d3d11");
    func_d3d11();
    return winetest_failures != 0;
}

int DescribeDevice(void)
{
    static const char *const Modules[] = {"ps4d3d11.dll", "d3d11.dll", "d3dcompiler_47.dll"};
    DXGI_ADAPTER_DESC Desc;
    ID3D11Device *Device;
    UINT i;

    Prepare(0, NULL, "device");
    Device = create_device(NULL);
    if (!Device)
        return 0;
    get_device_adapter_desc(Device, &Desc);
    printf("Adapter: %ls (%04x:%04x)\n", Desc.Description, Desc.VendorId, Desc.DeviceId);
    printf("Feature level: 0x%x\n", ID3D11Device_GetFeatureLevel(Device));
    for (i = 0; i < ARRAYSIZE(Modules); ++i)
    {
        WIN32_FILE_ATTRIBUTE_DATA File = {0};
        HMODULE Module = GetModuleHandleA(Modules[i]);
        char Path[MAX_PATH] = "";

        if (Module && GetModuleFileNameA(Module, Path, sizeof(Path)))
            GetFileAttributesExA(Path, GetFileExInfoStandard, &File);
        printf("%s: %s, %lu bytes\n", Modules[i], Module ? Path : "not loaded", File.nFileSizeLow);
    }
    ID3D11Device_Release(Device);
    return 1;
}
