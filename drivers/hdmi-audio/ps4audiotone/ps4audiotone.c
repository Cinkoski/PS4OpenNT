/*
 * PROJECT:     PS4OpenNT HDMI audio diagnostics
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Play a sine from a WaveRT buffer that is filled only once
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

/*
 * The buffer holds a whole number of cycles and is never written again, so the
 * controller alone keeps the tone going. A gap heard here comes from the
 * controller, the link or the display. If this tone is clean while ordinary
 * playback has gaps, look at the code that refills the buffer.
 */

#include <windows.h>
#include <initguid.h>
#include <setupapi.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAMPLE_RATE 48000
#define CHANNELS 2
#define FRAME_SIZE (CHANNELS * sizeof(SHORT))
#define BUFFER_FRAMES (SAMPLE_RATE / 50) /* 20 ms, as in shared-mode playback */
#define AMPLITUDE 4096.0 /* -18 dBFS */

static const GUID CategoryAudio = { STATIC_KSCATEGORY_AUDIO };
static const GUID CategoryRealtime = { 0xeb115ffc, 0x10c8, 0x4964, { 0x83, 0x1d, 0x6d, 0xcb, 0x02, 0xe6, 0xf2, 0x3f } };
static const GUID PropsetPin = { STATIC_KSPROPSETID_Pin };
static const GUID PropsetRtAudio = { STATIC_KSPROPSETID_RtAudio };
static const GUID PropsetConnection = { STATIC_KSPROPSETID_Connection };
static const GUID InterfaceSetStandard = { STATIC_KSINTERFACESETID_Standard };
static const GUID MediumSetStandard = { STATIC_KSMEDIUMSETID_Standard };
static const GUID FormatTypeAudio = { STATIC_KSDATAFORMAT_TYPE_AUDIO };
static const GUID FormatSubtypePcm = { STATIC_KSDATAFORMAT_SUBTYPE_PCM };
static const GUID FormatSpecifierWfx = { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX };

/* The SDK has no import libraries of setupapi and ksuser */
static HDEVINFO (WINAPI *pSetupDiGetClassDevsW)(const GUID *, PCWSTR, HWND, DWORD);
static BOOL (WINAPI *pSetupDiEnumDeviceInterfaces)(HDEVINFO, PSP_DEVINFO_DATA, const GUID *, DWORD, PSP_DEVICE_INTERFACE_DATA);
static BOOL (WINAPI *pSetupDiGetDeviceInterfaceAlias)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, const GUID *, PSP_DEVICE_INTERFACE_DATA);
static BOOL (WINAPI *pSetupDiGetDeviceInterfaceDetailW)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_W, DWORD, PDWORD, PSP_DEVINFO_DATA);
static BOOL (WINAPI *pSetupDiDestroyDeviceInfoList)(HDEVINFO);
static DWORD (WINAPI *pKsCreatePin)(HANDLE, PKSPIN_CONNECT, ACCESS_MASK, PHANDLE);

static BOOL LoadFunctions(void)
{
    HMODULE SetupApi = LoadLibraryW(L"setupapi.dll");
    HMODULE KsUser = LoadLibraryW(L"ksuser.dll");

    if (!SetupApi || !KsUser)
        return FALSE;
    pSetupDiGetClassDevsW = (void *)GetProcAddress(SetupApi, "SetupDiGetClassDevsW");
    pSetupDiEnumDeviceInterfaces = (void *)GetProcAddress(SetupApi, "SetupDiEnumDeviceInterfaces");
    pSetupDiGetDeviceInterfaceAlias = (void *)GetProcAddress(SetupApi, "SetupDiGetDeviceInterfaceAlias");
    pSetupDiGetDeviceInterfaceDetailW = (void *)GetProcAddress(SetupApi, "SetupDiGetDeviceInterfaceDetailW");
    pSetupDiDestroyDeviceInfoList = (void *)GetProcAddress(SetupApi, "SetupDiDestroyDeviceInfoList");
    pKsCreatePin = (void *)GetProcAddress(KsUser, "KsCreatePin");
    return pSetupDiGetClassDevsW && pSetupDiEnumDeviceInterfaces && pSetupDiGetDeviceInterfaceAlias &&
           pSetupDiGetDeviceInterfaceDetailW && pSetupDiDestroyDeviceInfoList && pKsCreatePin;
}

static BOOL KsProperty(HANDLE Object, PVOID In, ULONG InSize, PVOID Out, ULONG OutSize)
{
    OVERLAPPED Overlapped;
    DWORD Bytes = 0, Error;
    BOOL Ret;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return FALSE;
    Ret = DeviceIoControl(Object, IOCTL_KS_PROPERTY, In, InSize, Out, OutSize, &Bytes, &Overlapped);
    if (!Ret && GetLastError() == ERROR_IO_PENDING)
        Ret = GetOverlappedResult(Object, &Overlapped, &Bytes, TRUE);
    Error = GetLastError();
    CloseHandle(Overlapped.hEvent);
    SetLastError(Error);
    return Ret;
}

static BOOL GetPinProperty(HANDLE Filter, ULONG PinId, ULONG Id, PVOID Data, ULONG Size)
{
    KSP_PIN Property;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = PropsetPin;
    Property.Property.Id = Id;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.PinId = PinId;
    return KsProperty(Filter, &Property, sizeof(Property), Data, Size);
}

static BOOL SetPinState(HANDLE Pin, KSSTATE State)
{
    KSPROPERTY Property;

    ZeroMemory(&Property, sizeof(Property));
    Property.Set = PropsetConnection;
    Property.Id = KSPROPERTY_CONNECTION_STATE;
    Property.Flags = KSPROPERTY_TYPE_SET;
    if (KsProperty(Pin, &Property, sizeof(Property), &State, sizeof(State)))
        return TRUE;
    printf("setting pin state %d failed, error %lu\n", State, GetLastError());
    return FALSE;
}

static BOOL SetNotificationEvent(HANDLE Pin, ULONG Id, HANDLE Event)
{
    KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Property;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = PropsetRtAudio;
    Property.Property.Id = Id;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.NotificationEvent = Event;
    return KsProperty(Pin, &Property, sizeof(Property), NULL, 0);
}

/* Returns the render pin of the filter, or NULL */
static HANDLE OpenRenderPin(HANDLE Filter)
{
    struct
    {
        KSPIN_CONNECT Connect;
        KSDATAFORMAT_WAVEFORMATEX Format;
    } Request;
    ULONG Pins = 0, PinId;
    HANDLE Pin;
    DWORD Error;

    if (!GetPinProperty(Filter, 0, KSPROPERTY_PIN_CTYPES, &Pins, sizeof(Pins)))
        return NULL;
    for (PinId = 0; PinId < Pins; PinId++)
    {
        KSPIN_COMMUNICATION Communication = KSPIN_COMMUNICATION_NONE;
        KSPIN_DATAFLOW DataFlow = 0;

        if (!GetPinProperty(Filter, PinId, KSPROPERTY_PIN_COMMUNICATION, &Communication, sizeof(Communication)) ||
            (Communication != KSPIN_COMMUNICATION_SINK && Communication != KSPIN_COMMUNICATION_BOTH) ||
            !GetPinProperty(Filter, PinId, KSPROPERTY_PIN_DATAFLOW, &DataFlow, sizeof(DataFlow)) ||
            DataFlow != KSPIN_DATAFLOW_IN)
            continue;

        ZeroMemory(&Request, sizeof(Request));
        Request.Connect.Interface.Set = InterfaceSetStandard;
        Request.Connect.Interface.Id = KSINTERFACE_STANDARD_LOOPED_STREAMING;
        Request.Connect.Medium.Set = MediumSetStandard;
        Request.Connect.Medium.Id = KSMEDIUM_TYPE_ANYINSTANCE;
        Request.Connect.PinId = PinId;
        Request.Connect.Priority.PriorityClass = KSPRIORITY_NORMAL;
        Request.Connect.Priority.PrioritySubClass = 1;
        Request.Format.DataFormat.FormatSize = sizeof(Request.Format);
        Request.Format.DataFormat.SampleSize = FRAME_SIZE;
        Request.Format.DataFormat.MajorFormat = FormatTypeAudio;
        Request.Format.DataFormat.SubFormat = FormatSubtypePcm;
        Request.Format.DataFormat.Specifier = FormatSpecifierWfx;
        Request.Format.WaveFormatEx.wFormatTag = WAVE_FORMAT_PCM;
        Request.Format.WaveFormatEx.nChannels = CHANNELS;
        Request.Format.WaveFormatEx.nSamplesPerSec = SAMPLE_RATE;
        Request.Format.WaveFormatEx.wBitsPerSample = 16;
        Request.Format.WaveFormatEx.nBlockAlign = FRAME_SIZE;
        Request.Format.WaveFormatEx.nAvgBytesPerSec = SAMPLE_RATE * FRAME_SIZE;
        Pin = NULL;
        Error = pKsCreatePin(Filter, &Request.Connect, GENERIC_READ | GENERIC_WRITE, &Pin);
        if (!Error)
            return Pin;
        printf("  render pin %lu: cannot be opened, error %lu (in use by another program?)\n", PinId, Error);
    }
    return NULL;
}

/* Opens the wanted render pin. Filters are listed in the order they are numbered. */
static HANDLE OpenDevice(ULONG Wanted, HANDLE *FilterOut)
{
    SP_DEVICE_INTERFACE_DATA Interface, Alias;
    union
    {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W Detail;
        BYTE Bytes[sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) + 1024 * sizeof(WCHAR)];
    } Buffer;
    HANDLE Filter, Pin = NULL;
    ULONG Found = 0, Number;
    HDEVINFO Set;
    DWORD Index;

    Set = pSetupDiGetClassDevsW(&CategoryAudio, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (Set == INVALID_HANDLE_VALUE)
        return NULL;
    Interface.cbSize = sizeof(Interface);
    for (Index = 0; !Pin && pSetupDiEnumDeviceInterfaces(Set, NULL, &CategoryAudio, Index, &Interface); Index++)
    {
        Alias.cbSize = sizeof(Alias);
        if (!pSetupDiGetDeviceInterfaceAlias(Set, &Interface, &CategoryRealtime, &Alias) || !(Alias.Flags & SPINT_ACTIVE))
            continue;
        Buffer.Detail.cbSize = sizeof(Buffer.Detail);
        if (!pSetupDiGetDeviceInterfaceDetailW(Set, &Interface, &Buffer.Detail, sizeof(Buffer), NULL, NULL))
            continue;
        printf("filter %lu: %ls\n", Found, Buffer.Detail.DevicePath);
        Number = Found++;
        if (Wanted != MAXDWORD && Wanted != Number)
            continue;
        Filter = CreateFileW(Buffer.Detail.DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
        if (Filter == INVALID_HANDLE_VALUE)
        {
            printf("  cannot be opened, error %lu\n", GetLastError());
            continue;
        }
        Pin = OpenRenderPin(Filter);
        if (Pin)
            *FilterOut = Filter;
        else
            CloseHandle(Filter);
    }
    pSetupDiDestroyDeviceInfoList(Set);
    return Pin;
}

static BOOL FillBuffer(HANDLE Pin, ULONG Frequency, PULONG Frames)
{
    KSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION Property;
    KSRTAUDIO_BUFFER Buffer;
    ULONG Frame, Channel;
    SHORT *Samples;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = PropsetRtAudio;
    Property.Property.Id = KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.RequestedBufferSize = BUFFER_FRAMES * FRAME_SIZE;
    Property.NotificationCount = 2;
    ZeroMemory(&Buffer, sizeof(Buffer));
    if (!KsProperty(Pin, &Property, sizeof(Property), &Buffer, sizeof(Buffer)))
    {
        printf("no DMA buffer, error %lu\n", GetLastError());
        return FALSE;
    }
    *Frames = Buffer.ActualBufferSize / FRAME_SIZE;
    if (!*Frames || Buffer.ActualBufferSize % FRAME_SIZE || (ULONGLONG)*Frames * Frequency % SAMPLE_RATE)
    {
        printf("a buffer of %lu bytes does not hold whole cycles of %lu Hz\n", Buffer.ActualBufferSize, Frequency);
        return FALSE;
    }

    Samples = Buffer.BufferAddress;
    for (Frame = 0; Frame < *Frames; Frame++)
    {
        SHORT Sample = (SHORT)(AMPLITUDE * sin(2 * 3.14159265358979323846 * (Frame * Frequency % SAMPLE_RATE) / SAMPLE_RATE));

        for (Channel = 0; Channel < CHANNELS; Channel++)
            Samples[Frame * CHANNELS + Channel] = Sample;
    }
    MemoryBarrier();
    return TRUE;
}

/* Only observes the notifications. Late ones cannot disturb this tone, but they
 * would make a program that refills the buffer miss its deadline. */
static void WatchNotifications(HANDLE Event, ULONG Seconds, ULONG PeriodUs)
{
    LARGE_INTEGER Frequency, Start, Last, Now;
    ULONG Count = 0, Late = 0, Timeouts = 0;
    ULONGLONG Interval, MaxInterval = 0;

    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Start);
    Last = Start;
    do
    {
        DWORD Wait = WaitForSingleObject(Event, 1000);

        QueryPerformanceCounter(&Now);
        if (Wait == WAIT_OBJECT_0)
        {
            Interval = (ULONGLONG)(Now.QuadPart - Last.QuadPart) * 1000000 / Frequency.QuadPart;
            if (Count++)
            {
                MaxInterval = max(MaxInterval, Interval);
                if (Interval > PeriodUs + PeriodUs / 2)
                    Late++;
            }
            Last = Now;
        }
        else if (Wait == WAIT_TIMEOUT)
        {
            Timeouts++;
        }
        else
        {
            printf("waiting failed, error %lu\n", GetLastError());
            break;
        }
    } while (Now.QuadPart - Start.QuadPart < (LONGLONG)Seconds * Frequency.QuadPart);

    printf("notifications=%lu expected=%lu maxgap=%luus nominal=%luus late=%lu timeouts=%lu\n", Count,
           (ULONG)((ULONGLONG)(Now.QuadPart - Start.QuadPart) * 1000000 / Frequency.QuadPart / PeriodUs),
           (ULONG)MaxInterval, PeriodUs, Late, Timeouts);
}

int main(int argc, char **argv)
{
    ULONG Frequency = argc > 1 ? strtoul(argv[1], NULL, 10) : 1000;
    ULONG Seconds = argc > 2 ? strtoul(argv[2], NULL, 10) : 30;
    ULONG Wanted = argc > 3 ? strtoul(argv[3], NULL, 10) : MAXDWORD;
    HANDLE Filter = NULL, Pin, Event;
    ULONG Frames = 0;
    BOOL Running = FALSE;

    if (argc > 4 || (Frequency != 250 && Frequency != 1000) || Seconds < 1 || Seconds > 3600)
    {
        printf("usage: ps4audiotone [250|1000] [seconds, 1-3600] [filter number]\n"
               "Plays a sine from a DMA buffer that is filled once. Stop other playback first.\n");
        return 2;
    }
    if (!LoadFunctions())
    {
        printf("setupapi.dll or ksuser.dll is missing\n");
        return 1;
    }
    Pin = OpenDevice(Wanted, &Filter);
    if (!Pin)
    {
        printf("no usable WaveRT render pin\n");
        return 1;
    }

    Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (Event && FillBuffer(Pin, Frequency, &Frames))
    {
        printf("%lu Hz, %lu frames looped (%lu cycles), %lu s\n", Frequency, Frames, Frames * Frequency / SAMPLE_RATE, Seconds);
        if (!SetNotificationEvent(Pin, KSPROPERTY_RTAUDIO_REGISTER_NOTIFICATION_EVENT, Event))
        {
            printf("the notification event cannot be registered, error %lu\n", GetLastError());
        }
        else
        {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
            Running = SetPinState(Pin, KSSTATE_ACQUIRE) && SetPinState(Pin, KSSTATE_PAUSE) && SetPinState(Pin, KSSTATE_RUN);
            if (Running)
                WatchNotifications(Event, Seconds, (ULONG)((ULONGLONG)Frames * 1000000 / SAMPLE_RATE / 2));
            SetPinState(Pin, KSSTATE_PAUSE);
            SetPinState(Pin, KSSTATE_ACQUIRE);
            SetPinState(Pin, KSSTATE_STOP);
            SetNotificationEvent(Pin, KSPROPERTY_RTAUDIO_UNREGISTER_NOTIFICATION_EVENT, Event);
        }
    }
    CloseHandle(Pin);
    CloseHandle(Filter);
    if (Event)
        CloseHandle(Event);
    return Running ? 0 : 1;
}
