/*
 * PROJECT:     LiberNT PlayStation 4 Hardware Control Utility
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     CLI utility for ps4icc.sys (temperatures, fan threshold, LED)
 *              and ps4gpu.sys (Phase 2 GPU info and hardware self-tests)
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windows.h>
#include <d3dkmthk.h>
#include <ps4/ps4icc.h>
#include <ps4/ps4restart.h>
#include <ndk/exfuncs.h>
#include <ps4/ps4gpu_uapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

typedef NTSTATUS (APIENTRY *PFN_D3DKMTOpenAdapterFromGdiDisplayName)(
    D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME *);
typedef NTSTATUS (APIENTRY *PFN_D3DKMTOpenAdapterFromHdc)(
    D3DKMT_OPENADAPTERFROMHDC *);
typedef NTSTATUS (APIENTRY *PFN_D3DKMTCreateDevice)(D3DKMT_CREATEDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_D3DKMTEscape)(const D3DKMT_ESCAPE *);
typedef NTSTATUS (APIENTRY *PFN_D3DKMTDestroyDevice)(const D3DKMT_DESTROYDEVICE *);
typedef NTSTATUS (APIENTRY *PFN_D3DKMTCloseAdapter)(const D3DKMT_CLOSEADAPTER *);
typedef HDC (WINAPI *PFN_GET_DC)(HWND);
typedef INT (WINAPI *PFN_RELEASE_DC)(HWND, HDC);

typedef struct _PS4GPU_SESSION
{
    HMODULE                                 hGdi32;
    PFN_D3DKMTOpenAdapterFromGdiDisplayName pOpenAdapterFromGdiDisplayName;
    PFN_D3DKMTCreateDevice                  pCreateDevice;
    PFN_D3DKMTEscape                        pEscape;
    PFN_D3DKMTDestroyDevice                 pDestroyDevice;
    PFN_D3DKMTCloseAdapter                  pCloseAdapter;
    D3DKMT_HANDLE                           hAdapter;
    D3DKMT_HANDLE                           hDevice;
    WCHAR                                   DisplayName[32];
} PS4GPU_SESSION;

static BOOL Ps4GpuOpen(_Out_ PS4GPU_SESSION *Session, _Out_opt_ PS4GPU_ESCAPE_QUERY_INFO *InitialInfo);
static VOID Ps4GpuClose(_Inout_ PS4GPU_SESSION *Session);
static BOOL QueryWddmState(_In_ const PS4GPU_SESSION *Session, _Out_ PS4GPU_ESCAPE_QUERY_WDDM_STATE *Query);

typedef struct _LED_NAME_MAP
{
    PCWSTR Name;
    ULONG Mode;
} LED_NAME_MAP;

static const LED_NAME_MAP LedModes[] =
{
    { L"off",          PS4_LED_OFF },
    { L"white",        PS4_LED_WHITE },
    { L"blue",         PS4_LED_BLUE },
    { L"orange",       PS4_LED_ORANGE },
    { L"purple",       PS4_LED_PURPLE },
    { L"white-blue",   PS4_LED_WHITE_BLUE },
    { L"orange-blue",  PS4_LED_ORANGE_BLUE },
    { L"orange-white", PS4_LED_ORANGE_WHITE },
    { L"pulse-orange", PS4_LED_PULSE_ORANGE },
    { L"blink-orange", PS4_LED_PULSE_ORANGE },
    { L"blink-white",  PS4_LED_BLINK_WHITE },
    { L"blink-blue",   PS4_LED_BLINK_BLUE }
};

static VOID
PrintUsage(VOID)
{
    wprintf(L"LiberNT PlayStation 4 hardware control (ps4icc.sys / ps4gpu.sys)\n\n");
    wprintf(L"Usage:\n");
    wprintf(L"  ps4ctl status                 Show firmware, temperatures, and fan state\n");
    wprintf(L"  ps4ctl temp [--raw]           Show CPU, GPU, and EMC temperatures\n");
    wprintf(L"  ps4ctl fan [status]           Show current EMC fan PID threshold and status\n");
    wprintf(L"  ps4ctl fan auto               Restore factory EMC fan control (default %u C)\n",
            PS4_FAN_TEMP_DEFAULT_C);
    wprintf(L"  ps4ctl fan target <%u-%u>     Set EMC PID target temperature (C)\n",
            PS4_FAN_TEMP_MIN_C, PS4_FAN_TEMP_MAX_C);
    wprintf(L"  ps4ctl led <mode>             Set power-button LED mode:\n");
    wprintf(L"                                off | white | blue | orange | purple |\n");
    wprintf(L"                                white-blue | orange-blue | orange-white |\n");
    wprintf(L"                                pulse-orange | blink-white | blink-blue\n");
    wprintf(L"  ps4ctl gpu [test]             Show PS4 GPU hardware info, clocks, memory, and rings;\n");
    wprintf(L"                                with 'test', run sDMA/GFX7 self-tests and BO smoke test\n");
    wprintf(L"  ps4ctl gpu gfx3d-test         Run the render and compute data-integrity probes\n");
    wprintf(L"  ps4ctl gpu state              Show WDDM pending/fault/fence and VM state\n");
    wprintf(L"  ps4ctl gpu gart [samples]     Sample GART usage every 250 ms (1-1200 samples)\n");
    wprintf(L"  ps4ctl warmboot status        Check experimental software restart availability\n");
    wprintf(L"  ps4ctl warmboot restart       Restart LiberNT without resetting the console\n");
}

static BOOL
EnablePrivilege(HANDLE Token, PCWSTR Name)
{
    TOKEN_PRIVILEGES Privileges;

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    return LookupPrivilegeValueW(NULL, Name, &Privileges.Privileges[0].Luid) &&
           AdjustTokenPrivileges(Token, FALSE, &Privileges, 0, NULL, NULL) &&
           GetLastError() == ERROR_SUCCESS;
}

static BOOL
CheckWarmBootVariable(PCWSTR Name)
{
    UCHAR Value = 0;
    DWORD Size = GetFirmwareEnvironmentVariableExW(Name, PS4_WARMBOOT_GUID_STRING,
                                                   &Value, sizeof(Value), NULL);

    if (Size == sizeof(Value) && Value == PS4_WARMBOOT_VERSION)
        return TRUE;
    if (!Size)
        fwprintf(stderr, L"ps4ctl: %ls unavailable (error %lu)\n", Name, GetLastError());
    else
        fwprintf(stderr, L"ps4ctl: unsupported %ls version\n", Name);
    return FALSE;
}

static INT
CmdWarmBoot(INT Argc, PWSTR *Argv)
{
    HANDLE Token;
    BOOL Restart, Privileged;
    DWORD Error;
    PS4_WARMBOOT_REQUEST_V1 Request = {PS4_WARMBOOT_VERSION, GetCurrentProcessId(), GetCurrentThreadId()};
    NTSTATUS Status;

    if (Argc != 3 || (_wcsicmp(Argv[2], L"status") && _wcsicmp(Argv[2], L"restart")))
    {
        fwprintf(stderr, L"Usage: ps4ctl warmboot [status|restart]\n");
        return 2;
    }
    Restart = !_wcsicmp(Argv[2], L"restart");
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &Token))
    {
        fwprintf(stderr, L"ps4ctl: cannot open process token (error %lu)\n", GetLastError());
        return 1;
    }
    Privileged = EnablePrivilege(Token, SE_SYSTEM_ENVIRONMENT_NAME) &&
                 (!Restart || EnablePrivilege(Token, SE_SHUTDOWN_NAME));
    Error = GetLastError();
    CloseHandle(Token);
    if (!Privileged)
    {
        fwprintf(stderr, L"ps4ctl: run from an elevated administrator shell (error %lu)\n", Error);
        return 1;
    }
    if (!CheckWarmBootVariable(PS4_WARMBOOT_CAPABILITY) || !CheckWarmBootVariable(PS4_WARMBOOT_KERNEL))
        return 1;

    /* The miniport refuses diagnostic escapes while startup DMA is quarantined.
     * This is only a preflight; the stub must still prove quiescence. */
    {
        PS4GPU_SESSION Session;
        PS4GPU_ESCAPE_QUERY_WDDM_STATE State;
        BOOL Ready;

        if (!Ps4GpuOpen(&Session, NULL))
        {
            fwprintf(stderr, L"ps4ctl: warm restart blocked: PS4 GPU diagnostic query failed\n");
            return 1;
        }
        Ready = QueryWddmState(&Session, &State);
        Ps4GpuClose(&Session);
        if (!Ready)
            return 1;
        if (State.StateFlags & PS4GPU_WDDM_STATE_WARM_RESTART_BLOCKED)
        {
            fwprintf(stderr, L"ps4ctl: warm restart blocked: the PS4 GPU driver would refuse it "
                             L"(state flags 0x%08lx)\n", State.StateFlags);
            return 1;
        }
    }
    if (!Restart)
    {
        wprintf(L"PS4 warm restart available (protocol %u)\n", PS4_WARMBOOT_VERSION);
        return 0;
    }

    if (!SetFirmwareEnvironmentVariableExW(PS4_WARMBOOT_REQUEST, PS4_WARMBOOT_GUID_STRING,
                                            &Request, sizeof(Request),
                                            VARIABLE_ATTRIBUTE_NON_VOLATILE | VARIABLE_ATTRIBUTE_BOOTSERVICE_ACCESS |
                                            VARIABLE_ATTRIBUTE_RUNTIME_ACCESS))
    {
        fwprintf(stderr, L"ps4ctl: could not request warm restart (error %lu)\n", GetLastError());
        return 1;
    }

    wprintf(L"Requested a software restart of LiberNT.\n");
    fflush(stdout);
    Status = NtShutdownSystem(ShutdownReboot);
    if (!SetFirmwareEnvironmentVariableExW(PS4_WARMBOOT_REQUEST, PS4_WARMBOOT_GUID_STRING, NULL, 0,
                                            VARIABLE_ATTRIBUTE_NON_VOLATILE) &&
        GetLastError() != ERROR_ENVVAR_NOT_FOUND)
    {
        fwprintf(stderr, L"ps4ctl: could not clear warm restart request (error %lu)\n", GetLastError());
    }
    fwprintf(stderr, L"ps4ctl: restart returned unexpectedly (NTSTATUS 0x%08lx)\n", (ULONG)Status);
    return 1;
}

static HANDLE
OpenPs4Icc(
    _In_ DWORD Access)
{
    HANDLE Handle = CreateFileW(PS4ICC_WIN32_PATH,
                                Access,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                NULL,
                                OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL,
                                NULL);
    if (Handle == INVALID_HANDLE_VALUE)
    {
        fwprintf(stderr, L"ps4ctl: cannot open %ls (error %lu). Is ps4icc.sys loaded?\n",
                 PS4ICC_WIN32_PATH, GetLastError());
    }
    return Handle;
}

static VOID
PrintMilliC(
    _In_ PCWSTR Label,
    _In_ BOOL Valid,
    _In_ LONG MilliC,
    _In_opt_ PCWSTR Extra)
{
    if (!Valid)
    {
        wprintf(L"  %-12ls unavailable%ls\n", Label, Extra ? Extra : L"");
        return;
    }

    if (MilliC < 0)
    {
        LONG Abs = -MilliC;
        wprintf(L"  %-12ls -%ld.%02ld C%ls\n", Label, Abs / 1000, (Abs % 1000) / 10,
                Extra ? Extra : L"");
    }
    else
    {
        wprintf(L"  %-12ls %ld.%02ld C%ls\n", Label, MilliC / 1000, (MilliC % 1000) / 10,
                Extra ? Extra : L"");
    }
}

static PCWSTR
GpuSourceName(
    _In_ ULONG Source)
{
    switch (Source)
    {
        case PS4_GPU_SRC_APU_SMC:    return L" (SMC 0xC0300E0C)";
        case PS4_GPU_SRC_MULT_THERM: return L" (SMC CG_MULT_THERMAL_STATUS)";
        default:                     return L"";
    }
}

static INT
CmdTemp(
    _In_ HANDLE Device,
    _In_ BOOL Raw)
{
    PS4_ICC_TEMPS Temps;
    DWORD Returned = 0;

    if (!DeviceIoControl(Device, IOCTL_PS4_GET_TEMPS, NULL, 0,
                         &Temps, sizeof(Temps), &Returned, NULL))
    {
        fwprintf(stderr, L"ps4ctl: IOCTL_PS4_GET_TEMPS failed (error %lu)\n", GetLastError());
        return 1;
    }

    wprintf(L"Temperatures:\n");
    PrintMilliC(L"CPU:", (Temps.ValidMask & PS4_TEMP_VALID_CPU) != 0,
                Temps.CpuTempMilliC, L" (AMD F3xA4)");
    PrintMilliC(L"GPU:", (Temps.ValidMask & PS4_TEMP_VALID_GPU) != 0,
                Temps.GpuTempMilliC, GpuSourceName(Temps.GpuSource));
    PrintMilliC(L"EMC APU:", (Temps.ValidMask & PS4_TEMP_VALID_EMC) != 0,
                Temps.EmcTempMilliC, L" (ICC 0x0B/0x01)");
    if (Temps.ValidMask & PS4_TEMP_VALID_EMC_EXT)
    {
        PrintMilliC(L"EMC Ext:", TRUE, Temps.EmcExtTempMilliC, L" (ICC 0x0A/0x08)");
    }

    if (Raw)
    {
        wprintf(L"Raw diagnostics:\n");
        wprintf(L"  CPU F3xA4         0x%08lX\n", Temps.RawCpuF3xA4);
        wprintf(L"  GPU SMC 0xC0300E0C 0x%08lX\n", Temps.RawGpuApuSmc);
        wprintf(L"  GPU SMC 0xC0300014 0x%08lX\n", Temps.RawGpuMultTherm);
        wprintf(L"  ICC 0x0B/0x01     %02X %02X %02X %02X %02X %02X %02X %02X\n",
                Temps.RawEmc0B01[0], Temps.RawEmc0B01[1], Temps.RawEmc0B01[2], Temps.RawEmc0B01[3],
                Temps.RawEmc0B01[4], Temps.RawEmc0B01[5], Temps.RawEmc0B01[6], Temps.RawEmc0B01[7]);
        wprintf(L"  ICC 0x0A/0x08     len=%ld duty=0x%02X rpm16.16=0x%08lX\n",
                Temps.RawEmc0A08Status, Temps.RawEmc0A08Duty, Temps.RawEmc0A08Rpm16_16);
    }

    return 0;
}

static VOID
PrintFanState(
    _In_ const PS4_ICC_FAN_STATE *Fan)
{
    wprintf(L"Fan (EMC closed-loop PID):\n");
    if (Fan->Flags & PS4_FAN_FLAG_CFG_VALID)
    {
        wprintf(L"  Target temp: %u C (%ls, factory %u C, safe range %u-%u C)\n",
                Fan->TargetTempC,
                (Fan->Flags & PS4_FAN_FLAG_AUTO) ? L"auto" : L"custom",
                Fan->FactoryTempC,
                Fan->MinSafeTempC,
                Fan->MaxSafeTempC);
    }
    else
    {
        wprintf(L"  Target temp: unavailable\n");
    }

    if (Fan->Flags & PS4_FAN_FLAG_STAT_VALID)
    {
        wprintf(L"  EMC status:  duty_raw=%u", Fan->DutyRaw);
        if (Fan->Flags & PS4_FAN_FLAG_RPM_VALID)
            wprintf(L", rpm=%lu", Fan->Rpm);
        wprintf(L"\n");
    }
}

static INT
CmdStatus(
    _In_ HANDLE Device)
{
    PS4_ICC_INFO Info;
    PS4_ICC_FAN_STATE Fan;
    DWORD Returned = 0;
    ULONG i;

    if (!DeviceIoControl(Device, IOCTL_PS4_GET_INFO, NULL, 0,
                         &Info, sizeof(Info), &Returned, NULL))
    {
        fwprintf(stderr, L"ps4ctl: IOCTL_PS4_GET_INFO failed (error %lu)\n", GetLastError());
        return 1;
    }

    wprintf(L"PS4 Hardware Monitor (ps4icc ABI v%lu):\n", Info.Version);
    wprintf(L"  Southbridge: 104D:%04X (ICC=%ls, regs=0x%I64X, spm=0x%I64X)\n",
            Info.SouthbridgeDeviceId,
            (Info.Flags & PS4_INFO_FLAG_ICC_OK) ? L"ok" : L"offline",
            Info.IccRegsPhys, Info.SpmPhys);
    if (Info.FwVersionLength)
    {
        wprintf(L"  EMC FW:     ");
        for (i = 0; i < Info.FwVersionLength && i < sizeof(Info.FwVersion); i++)
            wprintf(L" %02X", Info.FwVersion[i]);
        wprintf(L"\n");
    }
    wprintf(L"  Sensors:     CPU=1022:%04X GPU=1002:%04X (BAR5=0x%I64X)\n",
            Info.CpuSensorDeviceId, Info.GpuDeviceId, Info.GpuBar5Phys);

    (VOID)CmdTemp(Device, FALSE);

    if (DeviceIoControl(Device, IOCTL_PS4_GET_FAN, NULL, 0,
                        &Fan, sizeof(Fan), &Returned, NULL))
    {
        PrintFanState(&Fan);
    }
    else
    {
        wprintf(L"Fan: unavailable (error %lu)\n", GetLastError());
    }

    return 0;
}

static INT
CmdFan(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    HANDLE Device;
    PS4_ICC_FAN_STATE Fan;
    PS4_ICC_FAN_SET SetReq;
    DWORD Returned = 0;

    if (argc < 3 || _wcsicmp(argv[2], L"status") == 0)
    {
        Device = OpenPs4Icc(GENERIC_READ);
        if (Device == INVALID_HANDLE_VALUE)
            return 1;
        if (!DeviceIoControl(Device, IOCTL_PS4_GET_FAN, NULL, 0,
                             &Fan, sizeof(Fan), &Returned, NULL))
        {
            fwprintf(stderr, L"ps4ctl: IOCTL_PS4_GET_FAN failed (error %lu)\n", GetLastError());
            CloseHandle(Device);
            return 1;
        }
        PrintFanState(&Fan);
        CloseHandle(Device);
        return 0;
    }

    if (_wcsicmp(argv[2], L"duty") == 0)
    {
        fwprintf(stderr,
                 L"ps4ctl: PS4 Baikal EMC controls the fan via a closed-loop PID temperature\n"
                 L"threshold (ICC 0x0A/0x06), not open-loop PWM duty (so the fan can never stall).\n"
                 L"Use: ps4ctl fan target <%u-%u>  or  ps4ctl fan auto\n",
                 PS4_FAN_TEMP_MIN_C, PS4_FAN_TEMP_MAX_C);
        return 2;
    }

    RtlZeroMemory(&SetReq, sizeof(SetReq));
    if (_wcsicmp(argv[2], L"auto") == 0)
    {
        SetReq.Mode = PS4_FAN_MODE_AUTO;
    }
    else if (_wcsicmp(argv[2], L"target") == 0)
    {
        PWSTR End = NULL;
        ULONG Val;

        if (argc < 4)
        {
            fwprintf(stderr, L"ps4ctl: specify target temperature (%u-%u C)\n",
                     PS4_FAN_TEMP_MIN_C, PS4_FAN_TEMP_MAX_C);
            return 2;
        }
        Val = wcstoul(argv[3], &End, 10);
        if (!argv[3][0] || (End && *End) || Val < PS4_FAN_TEMP_MIN_C || Val > PS4_FAN_TEMP_MAX_C)
        {
            fwprintf(stderr, L"ps4ctl: unsafe or invalid target temperature '%ls' (allowed: %u-%u C)\n",
                     argv[3], PS4_FAN_TEMP_MIN_C, PS4_FAN_TEMP_MAX_C);
            return 2;
        }
        SetReq.Mode = PS4_FAN_MODE_TARGET_TEMP;
        SetReq.TargetTempC = (UCHAR)Val;
    }
    else
    {
        PrintUsage();
        return 2;
    }

    Device = OpenPs4Icc(GENERIC_READ | GENERIC_WRITE);
    if (Device == INVALID_HANDLE_VALUE)
        return 1;

    RtlZeroMemory(&Fan, sizeof(Fan));
    if (!DeviceIoControl(Device, IOCTL_PS4_SET_FAN, &SetReq, sizeof(SetReq),
                         &Fan, sizeof(Fan), &Returned, NULL))
    {
        fwprintf(stderr, L"ps4ctl: IOCTL_PS4_SET_FAN failed (error %lu)\n", GetLastError());
        CloseHandle(Device);
        return 1;
    }

    if (Returned >= sizeof(Fan))
        PrintFanState(&Fan);
    else if (SetReq.Mode == PS4_FAN_MODE_AUTO)
        wprintf(L"Fan control restored to EMC auto mode.\n");
    else
        wprintf(L"Fan PID target temperature set to %u C.\n", SetReq.TargetTempC);

    CloseHandle(Device);
    return 0;
}

static INT
CmdLed(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    PS4_ICC_LED_SET Req;
    HANDLE Device;
    DWORD Returned = 0;
    ULONG i;
    BOOL Found = FALSE;

    if (argc < 3)
    {
        PrintUsage();
        return 2;
    }

    RtlZeroMemory(&Req, sizeof(Req));
    for (i = 0; i < ARRAYSIZE(LedModes); i++)
    {
        if (_wcsicmp(argv[2], LedModes[i].Name) == 0)
        {
            Req.Mode = LedModes[i].Mode;
            Found = TRUE;
            break;
        }
    }

    if (!Found)
    {
        fwprintf(stderr, L"ps4ctl: unknown LED mode '%ls'\n", argv[2]);
        PrintUsage();
        return 2;
    }

    Device = OpenPs4Icc(GENERIC_WRITE);
    if (Device == INVALID_HANDLE_VALUE)
        return 1;

    if (!DeviceIoControl(Device, IOCTL_PS4_SET_LED, &Req, sizeof(Req),
                         NULL, 0, &Returned, NULL))
    {
        fwprintf(stderr, L"ps4ctl: IOCTL_PS4_SET_LED failed (error %lu)\n", GetLastError());
        CloseHandle(Device);
        return 1;
    }

    wprintf(L"Power-button LED set to '%ls'.\n", argv[2]);
    CloseHandle(Device);
    return 0;
}

static PCWSTR
Ps4GpuAsicName(
    _In_ USHORT VendorId,
    _In_ USHORT DeviceId)
{
    if (VendorId != 0x1002)
        return L"Unknown";

    switch (DeviceId)
    {
        case 0x9920: return L"AMD Liverpool (PS4)";
        case 0x9922: return L"AMD Liverpool (PS4 Devkit/Slim)";
        case 0x9923: return L"AMD Liverpool (PS4 Slim)";
        case 0x9924: return L"AMD Gladius (PS4 Pro)";
        default:     return L"AMD GFX7/CIK";
    }
}

static VOID
Ps4GpuClose(
    _Inout_ PS4GPU_SESSION *Session)
{
    if (Session->hDevice != 0 && Session->pDestroyDevice != NULL)
    {
        D3DKMT_DESTROYDEVICE DestroyDev;
        RtlZeroMemory(&DestroyDev, sizeof(DestroyDev));
        DestroyDev.hDevice = Session->hDevice;
        (VOID)Session->pDestroyDevice(&DestroyDev);
        Session->hDevice = 0;
    }

    if (Session->hAdapter != 0 && Session->pCloseAdapter != NULL)
    {
        D3DKMT_CLOSEADAPTER CloseAd;
        RtlZeroMemory(&CloseAd, sizeof(CloseAd));
        CloseAd.hAdapter = Session->hAdapter;
        (VOID)Session->pCloseAdapter(&CloseAd);
        Session->hAdapter = 0;
    }

    if (Session->hGdi32 != NULL)
    {
        FreeLibrary(Session->hGdi32);
        Session->hGdi32 = NULL;
    }
}

static NTSTATUS
Ps4GpuEscape(
    _In_ const PS4GPU_SESSION *Session,
    _Inout_updates_bytes_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    D3DKMT_ESCAPE Esc;

    RtlZeroMemory(&Esc, sizeof(Esc));
    Esc.hAdapter = Session->hAdapter;
    Esc.hDevice = Session->hDevice;
    Esc.Type = D3DKMT_ESCAPE_DRIVERPRIVATE;
    Esc.pPrivateDriverData = Buffer;
    Esc.PrivateDriverDataSize = Size;
    return Session->pEscape(&Esc);
}

static BOOL
Ps4GpuTryAdapter(
    _Inout_ PS4GPU_SESSION *Session,
    _In_ D3DKMT_HANDLE hAdapter,
    _In_ PCWSTR DisplayName,
    _Out_opt_ PS4GPU_ESCAPE_QUERY_INFO *InitialInfo)
{
    D3DKMT_CREATEDEVICE CreateDev;
    D3DKMT_DESTROYDEVICE DestroyDev;
    D3DKMT_CLOSEADAPTER CloseAd;
    PS4GPU_ESCAPE_QUERY_INFO Query;
    NTSTATUS Status;

    RtlZeroMemory(&CreateDev, sizeof(CreateDev));
    CreateDev.hAdapter = hAdapter;
    Status = Session->pCreateDevice(&CreateDev);
    if (!NT_SUCCESS(Status) || CreateDev.hDevice == 0)
    {
        RtlZeroMemory(&CloseAd, sizeof(CloseAd));
        CloseAd.hAdapter = hAdapter;
        (VOID)Session->pCloseAdapter(&CloseAd);
        return FALSE;
    }

    Session->hAdapter = hAdapter;
    Session->hDevice = CreateDev.hDevice;
    wcscpy(Session->DisplayName, DisplayName);

    RtlZeroMemory(&Query, sizeof(Query));
    Query.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Query.Header.Op = PS4GPU_ESCAPE_OP_QUERY_INFO;
    Query.Header.Size = sizeof(Query);
    Query.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Query.Header.Status = STATUS_NOT_SUPPORTED;

    Status = Ps4GpuEscape(Session, &Query, sizeof(Query));
    if (NT_SUCCESS(Status) &&
        Query.Header.Magic == PS4GPU_ESCAPE_MAGIC &&
        NT_SUCCESS(Query.Header.Status))
    {
        if (InitialInfo != NULL)
            *InitialInfo = Query;
        return TRUE;
    }

    RtlZeroMemory(&DestroyDev, sizeof(DestroyDev));
    DestroyDev.hDevice = Session->hDevice;
    (VOID)Session->pDestroyDevice(&DestroyDev);
    Session->hDevice = 0;

    RtlZeroMemory(&CloseAd, sizeof(CloseAd));
    CloseAd.hAdapter = Session->hAdapter;
    (VOID)Session->pCloseAdapter(&CloseAd);
    Session->hAdapter = 0;
    return FALSE;
}

static BOOL
Ps4GpuOpen(
    _Out_ PS4GPU_SESSION *Session,
    _Out_opt_ PS4GPU_ESCAPE_QUERY_INFO *InitialInfo)
{
    PFN_D3DKMTOpenAdapterFromHdc OpenAdapterFromHdc;
    PFN_GET_DC GetDc;
    PFN_RELEASE_DC ReleaseDc;
    HMODULE User32;
    ULONG DisplayIdx;

    RtlZeroMemory(Session, sizeof(*Session));
    if (InitialInfo != NULL)
        RtlZeroMemory(InitialInfo, sizeof(*InitialInfo));

    Session->hGdi32 = LoadLibraryW(L"gdi32.dll");
    if (Session->hGdi32 == NULL)
    {
        fwprintf(stderr, L"ps4ctl: failed to load gdi32.dll (error %lu)\n", GetLastError());
        return FALSE;
    }

    Session->pOpenAdapterFromGdiDisplayName =
        (PFN_D3DKMTOpenAdapterFromGdiDisplayName)GetProcAddress(
            Session->hGdi32, "D3DKMTOpenAdapterFromGdiDisplayName");
    Session->pCreateDevice =
        (PFN_D3DKMTCreateDevice)GetProcAddress(Session->hGdi32, "D3DKMTCreateDevice");
    Session->pEscape =
        (PFN_D3DKMTEscape)GetProcAddress(Session->hGdi32, "D3DKMTEscape");
    Session->pDestroyDevice =
        (PFN_D3DKMTDestroyDevice)GetProcAddress(Session->hGdi32, "D3DKMTDestroyDevice");
    Session->pCloseAdapter =
        (PFN_D3DKMTCloseAdapter)GetProcAddress(Session->hGdi32, "D3DKMTCloseAdapter");

    if (Session->pOpenAdapterFromGdiDisplayName == NULL ||
        Session->pCreateDevice == NULL ||
        Session->pEscape == NULL ||
        Session->pDestroyDevice == NULL ||
        Session->pCloseAdapter == NULL)
    {
        fwprintf(stderr, L"ps4ctl: required D3DKMT exports are missing from gdi32.dll\n");
        Ps4GpuClose(Session);
        return FALSE;
    }

    for (DisplayIdx = 1; DisplayIdx <= 4; DisplayIdx++)
    {
        D3DKMT_OPENADAPTERFROMGDIDISPLAYNAME OpenData;
        NTSTATUS Status;

        RtlZeroMemory(&OpenData, sizeof(OpenData));
        swprintf(OpenData.DeviceName, ARRAYSIZE(OpenData.DeviceName),
                 L"\\\\.\\DISPLAY%lu", DisplayIdx);

        Status = Session->pOpenAdapterFromGdiDisplayName(&OpenData);
        if (!NT_SUCCESS(Status) || OpenData.hAdapter == 0)
            continue;

        if (Ps4GpuTryAdapter(Session, OpenData.hAdapter,
                             OpenData.DeviceName, InitialInfo))
            return TRUE;
    }

    OpenAdapterFromHdc =
        (PFN_D3DKMTOpenAdapterFromHdc)GetProcAddress(
            Session->hGdi32, "D3DKMTOpenAdapterFromHdc");
    User32 = LoadLibraryW(L"user32.dll");
    GetDc = User32 != NULL ? (PFN_GET_DC)GetProcAddress(User32, "GetDC") : NULL;
    ReleaseDc = User32 != NULL ?
                (PFN_RELEASE_DC)GetProcAddress(User32, "ReleaseDC") : NULL;
    if (OpenAdapterFromHdc != NULL && GetDc != NULL && ReleaseDc != NULL)
    {
        D3DKMT_OPENADAPTERFROMHDC OpenData;
        HDC ScreenDc = GetDc(NULL);

        if (ScreenDc != NULL)
        {
            NTSTATUS Status;

            RtlZeroMemory(&OpenData, sizeof(OpenData));
            OpenData.hDc = ScreenDc;
            Status = OpenAdapterFromHdc(&OpenData);
            (VOID)ReleaseDc(NULL, ScreenDc);
            if (NT_SUCCESS(Status) && OpenData.hAdapter != 0 &&
                Ps4GpuTryAdapter(Session, OpenData.hAdapter,
                                 L"primary display", InitialInfo))
            {
                FreeLibrary(User32);
                return TRUE;
            }
        }
    }
    if (User32 != NULL)
        FreeLibrary(User32);

    fwprintf(stderr,
             L"ps4ctl: no PS4GPU WDDM adapter responded on \\\\.\\DISPLAY1..4 or the primary display. Is ps4gpu.sys loaded?\n");
    Ps4GpuClose(Session);
    return FALSE;
}

static VOID
PrintGpuCaps(
    _In_ ULONG Caps)
{
    static const struct
    {
        ULONG Bit;
        PCWSTR Name;
    } CapNames[] =
    {
        { PS4GPU_CAP_DCE8_DISPLAY,     L"DCE8" },
        { PS4GPU_CAP_HDMI_BRIDGE,      L"HDMI" },
        { PS4GPU_CAP_HW_CURSOR,        L"HW_CURSOR" },
        { PS4GPU_CAP_GMC7,             L"GMC7" },
        { PS4GPU_CAP_GART,             L"GART" },
        { PS4GPU_CAP_GPUVM,            L"GPUVM" },
        { PS4GPU_CAP_SDMA0,            L"SDMA0" },
        { PS4GPU_CAP_SDMA1,            L"SDMA1" },
        { PS4GPU_CAP_GFX7_RING,        L"GFX7" },
        { PS4GPU_CAP_COMPUTE_RING,     L"COMPUTE" },
        { PS4GPU_CAP_CLK_UNLOCKED,     L"CLK_UNLOCKED" },
        { PS4GPU_CAP_SDMA_SELFTEST_OK, L"SDMA_OK" },
        { PS4GPU_CAP_GFX_SELFTEST_OK,  L"GFX_OK" }
    };
    ULONG i;
    BOOL First = TRUE;

    wprintf(L"  Capabilities:   0x%08lX [", Caps);
    for (i = 0; i < ARRAYSIZE(CapNames); i++)
    {
        if (Caps & CapNames[i].Bit)
        {
            wprintf(L"%ls%ls", First ? L"" : L" ", CapNames[i].Name);
            First = FALSE;
        }
    }
    wprintf(L"]\n");
}

static VOID
PrintGpuInfo(
    _In_ PCWSTR DisplayName,
    _In_ const PS4GPU_ESCAPE_QUERY_INFO *Info)
{
    wprintf(L"PS4 GPU Hardware Info (ps4gpu.sys, ABI v%lu, %ls):\n",
            Info->Header.AbiVersion, DisplayName);
    wprintf(L"  PCI ID:         %04X:%04X (%ls)\n",
            (ULONG)Info->PciVendorId,
            (ULONG)Info->PciDeviceId,
            Ps4GpuAsicName(Info->PciVendorId, Info->PciDeviceId));
    wprintf(L"  SCLK:           %lu MHz%ls\n",
            Info->SclkMhz,
            (Info->Caps & PS4GPU_CAP_CLK_UNLOCKED) ? L" (unlocked)" : L"");
    wprintf(L"  Display:        %lux%lu (pitch %lu bytes)\n",
            Info->ScreenWidth, Info->ScreenHeight, Info->ScreenPitch);
    wprintf(L"  VRAM:           phys=0x%I64X mc=0x%I64X total=%I64u MiB free=%I64u MiB\n",
            Info->VramPhysBase,
            Info->VramMcBase,
            Info->VramTotalBytes / (1024ULL * 1024ULL),
            Info->VramFreeBytes / (1024ULL * 1024ULL));
    wprintf(L"  GART:           mc=0x%I64X size=%I64u MiB\n",
            Info->GartMcBase,
            Info->GartSizeBytes / (1024ULL * 1024ULL));
    wprintf(L"  GFX7 Config:    GB_ADDR_CONFIG=0x%08lX SE=%lu SH/SE=%lu MaxCU/SH=%lu ActiveCUs=%lu RBs=%lu (mask=0x%08lX)\n",
            Info->GbAddrConfig,
            Info->NumShaderEngines,
            Info->NumShPerSe,
            Info->MaxCuPerSh,
            Info->ActiveCuCount,
            Info->NumRbPipes,
            Info->EnabledRbMask);
    PrintGpuCaps(Info->Caps);
    wprintf(L"  Ring Fences:    SDMA0=%I64u GFX=%I64u Compute=%I64u\n",
            Info->SdmaCompletedFence,
            Info->GfxCompletedFence,
            Info->ComputeCompletedFence);
    wprintf(L"  Phase 2 Status: HW=0x%08lX (%ls), sDMA=0x%08lX (%ls), GFX7=0x%08lX (%ls, sentinel=0x%08lX)\n",
            (ULONG)Info->HwInitStatus,
            NT_SUCCESS(Info->HwInitStatus) ? L"OK" : L"FAIL",
            (ULONG)Info->SdmaTestStatus,
            NT_SUCCESS(Info->SdmaTestStatus) ? L"PASS" : L"FAIL",
            (ULONG)Info->GfxTestStatus,
            NT_SUCCESS(Info->GfxTestStatus) ? L"PASS" : L"FAIL",
            Info->GfxTestSentinel);
}

static BOOL
RunBoSmokeTest(
    _In_ const PS4GPU_SESSION *Session,
    _In_ ULONG Domain,
    _In_ PCWSTR DomainName)
{
    PS4GPU_ESCAPE_BO_CREATE CreateReq;
    PS4GPU_ESCAPE_BO_RW RwReq;
    PS4GPU_ESCAPE_BO_DESTROY DestroyReq;
    UCHAR Expected[256];
    NTSTATUS Status;
    ULONG i;
    ULONG BoHandle = 0;
    BOOL Ok = FALSE;

    RtlZeroMemory(&CreateReq, sizeof(CreateReq));
    CreateReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    CreateReq.Header.Op = PS4GPU_ESCAPE_OP_BO_CREATE;
    CreateReq.Header.Size = sizeof(CreateReq);
    CreateReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    CreateReq.Size = 64ULL * 1024ULL;
    CreateReq.Alignment = 4096ULL;
    CreateReq.Domain = Domain;
    CreateReq.Flags = PS4GPU_BO_FLAG_CPU_ACCESS | PS4GPU_BO_FLAG_ZERO_INIT;

    Status = Ps4GpuEscape(Session, &CreateReq, sizeof(CreateReq));
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(CreateReq.Header.Status) || CreateReq.BoHandle == 0)
    {
        wprintf(L"  BO [%ls]: FAIL (BO_CREATE escape=0x%08lX kmd=0x%08lX)\n",
                DomainName, (ULONG)Status, (ULONG)CreateReq.Header.Status);
        return FALSE;
    }

    BoHandle = CreateReq.BoHandle;

    /* Prepare deterministic pattern and write at offset 0 and page 1 (offset 4096) */
    for (i = 0; i < sizeof(Expected); i++)
        Expected[i] = (UCHAR)((i * 37UL + Domain * 13UL + 0xA5UL) & 0xFFUL);

    RtlZeroMemory(&RwReq, sizeof(RwReq));
    RwReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    RwReq.Header.Op = PS4GPU_ESCAPE_OP_BO_RW;
    RwReq.Header.Size = sizeof(RwReq);
    RwReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    RwReq.BoHandle = BoHandle;
    RwReq.IsWrite = 1;
    RwReq.Offset = 0;
    RwReq.Length = sizeof(Expected);
    memcpy(RwReq.Data, Expected, sizeof(Expected));

    Status = Ps4GpuEscape(Session, &RwReq, sizeof(RwReq));
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(RwReq.Header.Status))
    {
        wprintf(L"  BO [%ls]: FAIL (BO_RW write@0 escape=0x%08lX kmd=0x%08lX)\n",
                DomainName, (ULONG)Status, (ULONG)RwReq.Header.Status);
        goto Cleanup;
    }

    RtlZeroMemory(&RwReq, sizeof(RwReq));
    RwReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    RwReq.Header.Op = PS4GPU_ESCAPE_OP_BO_RW;
    RwReq.Header.Size = sizeof(RwReq);
    RwReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    RwReq.BoHandle = BoHandle;
    RwReq.IsWrite = 1;
    RwReq.Offset = 4096;
    RwReq.Length = sizeof(Expected);
    for (i = 0; i < sizeof(Expected); i++)
        RwReq.Data[i] = (UCHAR)(Expected[i] ^ 0x5AU);

    Status = Ps4GpuEscape(Session, &RwReq, sizeof(RwReq));
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(RwReq.Header.Status))
    {
        wprintf(L"  BO [%ls]: FAIL (BO_RW write@4096 escape=0x%08lX kmd=0x%08lX)\n",
                DomainName, (ULONG)Status, (ULONG)RwReq.Header.Status);
        goto Cleanup;
    }

    /* Read back offset 0 and verify */
    RtlZeroMemory(&RwReq, sizeof(RwReq));
    RwReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    RwReq.Header.Op = PS4GPU_ESCAPE_OP_BO_RW;
    RwReq.Header.Size = sizeof(RwReq);
    RwReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    RwReq.BoHandle = BoHandle;
    RwReq.IsWrite = 0;
    RwReq.Offset = 0;
    RwReq.Length = sizeof(Expected);

    Status = Ps4GpuEscape(Session, &RwReq, sizeof(RwReq));
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(RwReq.Header.Status))
    {
        wprintf(L"  BO [%ls]: FAIL (BO_RW read@0 escape=0x%08lX kmd=0x%08lX)\n",
                DomainName, (ULONG)Status, (ULONG)RwReq.Header.Status);
        goto Cleanup;
    }

    if (memcmp(RwReq.Data, Expected, sizeof(Expected)) != 0)
    {
        wprintf(L"  BO [%ls]: FAIL (data mismatch at offset 0)\n", DomainName);
        goto Cleanup;
    }

    /* Read back offset 4096 and verify */
    RtlZeroMemory(&RwReq, sizeof(RwReq));
    RwReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    RwReq.Header.Op = PS4GPU_ESCAPE_OP_BO_RW;
    RwReq.Header.Size = sizeof(RwReq);
    RwReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    RwReq.BoHandle = BoHandle;
    RwReq.IsWrite = 0;
    RwReq.Offset = 4096;
    RwReq.Length = sizeof(Expected);

    Status = Ps4GpuEscape(Session, &RwReq, sizeof(RwReq));
    if (!NT_SUCCESS(Status) || !NT_SUCCESS(RwReq.Header.Status))
    {
        wprintf(L"  BO [%ls]: FAIL (BO_RW read@4096 escape=0x%08lX kmd=0x%08lX)\n",
                DomainName, (ULONG)Status, (ULONG)RwReq.Header.Status);
        goto Cleanup;
    }

    for (i = 0; i < sizeof(Expected); i++)
    {
        if (RwReq.Data[i] != (UCHAR)(Expected[i] ^ 0x5AU))
        {
            wprintf(L"  BO [%ls]: FAIL (data mismatch at offset %lu: got 0x%02X expected 0x%02X)\n",
                    DomainName, 4096UL + i, (ULONG)RwReq.Data[i],
                    (ULONG)(UCHAR)(Expected[i] ^ 0x5AU));
            goto Cleanup;
        }
    }

    Ok = TRUE;

Cleanup:
    if (BoHandle != 0)
    {
        RtlZeroMemory(&DestroyReq, sizeof(DestroyReq));
        DestroyReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        DestroyReq.Header.Op = PS4GPU_ESCAPE_OP_BO_DESTROY;
        DestroyReq.Header.Size = sizeof(DestroyReq);
        DestroyReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        DestroyReq.BoHandle = BoHandle;

        Status = Ps4GpuEscape(Session, &DestroyReq, sizeof(DestroyReq));
        if (!NT_SUCCESS(Status) || !NT_SUCCESS(DestroyReq.Header.Status))
        {
            wprintf(L"  BO [%ls]: FAIL (BO_DESTROY escape=0x%08lX kmd=0x%08lX)\n",
                    DomainName, (ULONG)Status, (ULONG)DestroyReq.Header.Status);
            Ok = FALSE;
        }
    }

    if (Ok)
    {
        wprintf(L"  BO [%ls]: PASS (handle=%lu mc=0x%I64X size=%I64u KiB, 512 B verified)\n",
                DomainName,
                BoHandle,
                CreateReq.GpuMcAddr,
                CreateReq.ActualSize / 1024ULL);
    }

    return Ok;
}

static INT
RunGfx3dTest(_In_ const PS4GPU_SESSION *Session)
{
    PS4GPU_ESCAPE_GFX3D_TEST Request = {0};
    NTSTATUS Status;
    BOOL Passed;

    Request.Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Request.Header.Op = PS4GPU_ESCAPE_OP_GFX3D_TEST;
    Request.Header.Size = sizeof(Request);
    Request.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Status = Ps4GpuEscape(Session, &Request, sizeof(Request));
    if (Status != STATUS_SUCCESS)
    {
        fwprintf(stderr, L"  GFX3D_TEST escape failed (0x%08lX)\n", (ULONG)Status);
        return 1;
    }

    Passed = Request.Header.Status == STATUS_SUCCESS &&
             Request.RenderStatus == STATUS_SUCCESS &&
             Request.ComputeStatus == STATUS_SUCCESS &&
             Request.RenderFence != 0 && Request.ComputeFence != 0 &&
             Request.ComputeElements != 0 && Request.ComputeErrors == 0;
    wprintf(L"PS4_GFX3D_TEST render=0x%08lX compute=0x%08lX kmd=0x%08lX "
            L"render_fence=%I64u compute_fence=%I64u corner=0x%08lX center=0x%08lX "
            L"elements=%lu errors=%lu result=%ls\n",
            (ULONG)Request.RenderStatus, (ULONG)Request.ComputeStatus, (ULONG)Request.Header.Status,
            Request.RenderFence, Request.ComputeFence, Request.CornerPixelArgb,
            Request.CenterPixelArgb, Request.ComputeElements, Request.ComputeErrors,
            Passed ? L"pass" : L"fail");
    return Passed ? 0 : 1;
}

static INT
RunGartQuery(INT argc, PWSTR *argv)
{
    PS4GPU_SESSION Session;
    ULONG Samples = 1;
    INT Result = 0;
    ULONGLONG Start;

    if (argc == 4 && argv[3][0] >= L'0' && argv[3][0] <= L'9')
    {
        PWSTR End;
        Samples = wcstoul(argv[3], &End, 10);
        if (*End)
            Samples = 0;
    }
    else if (argc != 3)
        Samples = 0;
    if (Samples == 0 || Samples > 1200)
    {
        fwprintf(stderr, L"Usage: ps4ctl gpu gart [samples: 1-1200]\n");
        return 2;
    }
    if (!Ps4GpuOpen(&Session, NULL))
        return 1;

    Start = GetTickCount64();
    for (ULONG Index = 0; Index < Samples; ++Index)
    {
        PS4GPU_ESCAPE_QUERY_GART Query = {0};
        NTSTATUS Status;

        Query.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        Query.Header.Op = PS4GPU_ESCAPE_OP_QUERY_GART;
        Query.Header.Size = sizeof(Query);
        Query.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
        Query.Header.Status = STATUS_NOT_SUPPORTED;
        Status = Ps4GpuEscape(&Session, &Query, sizeof(Query));
        if (Status != STATUS_SUCCESS || Query.Header.Status != STATUS_SUCCESS)
        {
            fwprintf(stderr, L"ps4ctl: GART query failed (escape=0x%08lX op=0x%08lX)\n",
                     (ULONG)Status, (ULONG)Query.Header.Status);
            Result = 1;
            break;
        }
        if (!Query.CapacityPages || Query.UsedPages > Query.PeakUsedPages ||
            Query.PeakUsedPages > Query.PeakEndPage || Query.PeakEndPage > Query.CapacityPages ||
            Query.LargestFreePages > Query.CapacityPages - Query.UsedPages)
        {
            fwprintf(stderr, L"ps4ctl: inconsistent GART page counts\n");
            Result = 1;
            break;
        }
        wprintf(L"PS4_GART sample=%lu elapsed_ms=%I64u capacity_pages=%lu used_pages=%lu "
                L"largest_free_pages=%lu peak_used_pages=%lu peak_end_page=%lu failed_fits=%lu\n",
                Index, GetTickCount64() - Start, Query.CapacityPages, Query.UsedPages,
                Query.LargestFreePages, Query.PeakUsedPages, Query.PeakEndPage, Query.FailedFits);
        fflush(stdout);
        if (Index + 1 < Samples)
            Sleep(250);
    }
    Ps4GpuClose(&Session);
    return Result;
}

static BOOL
QueryWddmState(
    _In_ const PS4GPU_SESSION *Session,
    _Out_ PS4GPU_ESCAPE_QUERY_WDDM_STATE *Query)
{
    NTSTATUS Status;

    RtlZeroMemory(Query, sizeof(*Query));
    Query->Header.Magic = PS4GPU_ESCAPE_MAGIC;
    Query->Header.Op = PS4GPU_ESCAPE_OP_QUERY_WDDM_STATE;
    Query->Header.Size = sizeof(*Query);
    Query->Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;
    Query->Header.Status = STATUS_NOT_SUPPORTED;
    Status = Ps4GpuEscape(Session, Query, sizeof(*Query));
    if (Status == STATUS_SUCCESS && Query->Header.Status == STATUS_SUCCESS)
        return TRUE;
    fwprintf(stderr, L"ps4ctl: WDDM state query failed (escape=0x%08lX op=0x%08lX)\n",
             (ULONG)Status, (ULONG)Query->Header.Status);
    return FALSE;
}

static INT
RunWddmState(
    _In_ PS4GPU_SESSION *Session)
{
    PS4GPU_ESCAPE_QUERY_WDDM_STATE Query;

    if (!QueryWddmState(Session, &Query))
        return 1;

    wprintf(L"PS4_WDDM_STATE version=%lu flags=0x%08lx pending=%lu/%lu:%lu "
            L"faulted=%lu status=0x%08lx head_state=%lu head_engine=%lu "
            L"head_wddm=%lu head_hw=%I64u sw_handoff=%lu\n",
            Query.Version, Query.StateFlags, Query.PendingHead, Query.PendingTail,
            Query.PendingCount, Query.FaultedFence, (ULONG)Query.FaultStatus,
            Query.HeadState, Query.HeadEngine, Query.HeadWddmFence,
            Query.HeadHwFence, Query.SwHandoffFence);
    wprintf(L"PS4_WDDM_FENCES last_sdma=%I64u last_gfx=%I64u gfx=%I64u/%I64u "
            L"sdma=%I64u/%I64u vidmm=%I64u directions=0x%lx\n",
            Query.LastSdmaFence, Query.LastGfxFence,
            Query.GfxRingNextFence, Query.GfxRingCompletedFence,
            Query.SdmaNextFence, Query.SdmaCompletedFence,
            Query.VidMmUnretiredFence, Query.VidMmCompletedDirections);
    wprintf(L"PS4_WDDM_FAULT vm_address=0x%I64x vm_status=0x%08lx vm_client=%lu "
            L"vm_faults=%I64u ih_overflows=%I64u\n",
            Query.LastVmFaultAddress, Query.LastVmFaultStatus,
            Query.LastVmFaultClient, Query.VmFaultCount, Query.IhOverflowCount);
    wprintf(L"PS4_WDDM_COUNTS submits=%I64u pumps=%I64u softgpu=%I64u virtual=%I64u "
            L"watchdogs=%I64u faults=%I64u tdrs=%I64u preempts=%I64u/%I64u\n",
            Query.HwSubmits, Query.QueuedHwPumps, Query.DeferredSoftGpu,
            Query.VirtualSubmits, Query.WatchdogTicks, Query.DmaFaults,
            Query.TdrResets, Query.PreemptionRequests, Query.PreemptionsCompleted);
    return 0;
}

static INT
CmdGpu(
    _In_ INT argc,
    _In_ PWSTR *argv)
{
    PS4GPU_SESSION Session;
    PS4GPU_ESCAPE_QUERY_INFO Info;
    BOOL RunTest = FALSE;
    BOOL RunGfx3d = FALSE;
    BOOL QueryState = FALSE;

    if (argc >= 3)
    {
        if (_wcsicmp(argv[2], L"gart") == 0)
        {
            return RunGartQuery(argc, argv);
        }
        if (_wcsicmp(argv[2], L"test") == 0)
        {
            RunTest = TRUE;
        }
        else if (_wcsicmp(argv[2], L"gfx3d-test") == 0)
        {
            RunGfx3d = TRUE;
        }
        else if (_wcsicmp(argv[2], L"state") == 0)
        {
            QueryState = TRUE;
        }
        else if (_wcsicmp(argv[2], L"info") != 0 && _wcsicmp(argv[2], L"status") != 0)
        {
            fwprintf(stderr, L"ps4ctl: unknown gpu subcommand '%ls'\n", argv[2]);
            PrintUsage();
            return 2;
        }
    }

    if (!Ps4GpuOpen(&Session, &Info))
        return 1;

    if (RunGfx3d)
    {
        INT Result = RunGfx3dTest(&Session);
        Ps4GpuClose(&Session);
        return Result;
    }
    if (QueryState)
    {
        INT Result = RunWddmState(&Session);
        Ps4GpuClose(&Session);
        return Result;
    }

    if (!RunTest)
    {
        PrintGpuInfo(Session.DisplayName, &Info);
        Ps4GpuClose(&Session);
        return 0;
    }

    {
        PS4GPU_ESCAPE_RUN_SELFTEST TestReq;
        NTSTATUS Status;
        BOOL AllPassed = TRUE;

        wprintf(L"Running PS4 GPU hardware self-tests on %ls (%04X:%04X)...\n",
                Session.DisplayName,
                (ULONG)Info.PciVendorId,
                (ULONG)Info.PciDeviceId);

        RtlZeroMemory(&TestReq, sizeof(TestReq));
        TestReq.Header.Magic = PS4GPU_ESCAPE_MAGIC;
        TestReq.Header.Op = PS4GPU_ESCAPE_OP_RUN_SELFTEST;
        TestReq.Header.Size = sizeof(TestReq);
        TestReq.Header.AbiVersion = PS4GPU_ESCAPE_ABI_VERSION;

        Status = Ps4GpuEscape(&Session, &TestReq, sizeof(TestReq));
        if (!NT_SUCCESS(Status))
        {
            fwprintf(stderr, L"  RUN_SELFTEST escape failed (0x%08lX)\n", (ULONG)Status);
            AllPassed = FALSE;
        }
        else
        {
            BOOL SdmaOk = NT_SUCCESS(TestReq.SdmaStatus);
            BOOL GfxOk = NT_SUCCESS(TestReq.GfxStatus);

            wprintf(L"  sDMA self-test: %ls (status=0x%08lX, %lu us, verify=0x%08lX, fence=%I64u)\n",
                    SdmaOk ? L"PASS" : L"FAIL",
                    (ULONG)TestReq.SdmaStatus,
                    TestReq.SdmaDurationUs,
                    TestReq.SdmaVerifyWord,
                    TestReq.SdmaFence);
            wprintf(L"  GFX7 self-test: %ls (status=0x%08lX, %lu us, sentinel=0x%08lX, fence=%I64u)\n",
                    GfxOk ? L"PASS" : L"FAIL",
                    (ULONG)TestReq.GfxStatus,
                    TestReq.GfxDurationUs,
                    TestReq.GfxSentinel,
                    TestReq.GfxFence);

            if (!SdmaOk || !GfxOk)
                AllPassed = FALSE;
        }

        if (Info.Caps & PS4GPU_CAP_GMC7)
        {
            if (!RunBoSmokeTest(&Session, PS4GPU_BO_DOMAIN_VRAM, L"VRAM"))
                AllPassed = FALSE;

            if (Info.Caps & PS4GPU_CAP_GART)
            {
                if (!RunBoSmokeTest(&Session, PS4GPU_BO_DOMAIN_GTT, L"GTT"))
                    AllPassed = FALSE;
            }
        }
        else
        {
            wprintf(L"  BO smoke test:  SKIP (GMC7 not initialized, HwInitStatus=0x%08lX)\n",
                    (ULONG)Info.HwInitStatus);
            AllPassed = FALSE;
        }

        wprintf(L"Result: %ls\n", AllPassed ? L"ALL TESTS PASSED" : L"FAILED");
        Ps4GpuClose(&Session);
        return AllPassed ? 0 : 1;
    }
}

INT wmain(INT argc, PWSTR *argv)
{
    HANDLE Device;
    INT Rc;

    if (argc < 2 || _wcsicmp(argv[1], L"-h") == 0 ||
        _wcsicmp(argv[1], L"--help") == 0 || _wcsicmp(argv[1], L"/?") == 0)
    {
        PrintUsage();
        return argc < 2 ? 2 : 0;
    }

    if (_wcsicmp(argv[1], L"status") == 0)
    {
        Device = OpenPs4Icc(GENERIC_READ);
        if (Device == INVALID_HANDLE_VALUE)
            return 1;
        Rc = CmdStatus(Device);
        CloseHandle(Device);
        return Rc;
    }

    if (_wcsicmp(argv[1], L"temp") == 0)
    {
        BOOL Raw = (argc >= 3 && (_wcsicmp(argv[2], L"--raw") == 0 || _wcsicmp(argv[2], L"-r") == 0));

        Device = OpenPs4Icc(GENERIC_READ);
        if (Device == INVALID_HANDLE_VALUE)
            return 1;
        Rc = CmdTemp(Device, Raw);
        CloseHandle(Device);
        return Rc;
    }

    if (_wcsicmp(argv[1], L"fan") == 0)
        return CmdFan(argc, argv);

    if (_wcsicmp(argv[1], L"led") == 0)
        return CmdLed(argc, argv);

    if (_wcsicmp(argv[1], L"gpu") == 0)
        return CmdGpu(argc, argv);

    if (_wcsicmp(argv[1], L"warmboot") == 0)
        return CmdWarmBoot(argc, argv);

    fwprintf(stderr, L"ps4ctl: unknown command '%ls'\n", argv[1]);
    PrintUsage();
    return 2;
}
