/*
 * PROJECT:     LiberNT PlayStation 4 GPU User-Mode Drivers
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Opt-in performance counters of one user-mode driver in one process
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

/*
 * Include this in one source file of a driver. The counters are off unless
 * UmdStatsPresents in the Parameters key of the ps4gpu service is N > 0; then
 * every N presents write one line. See docs/ps4-gpu/README.md. Off, a counter
 * costs one test of a variable.
 */

#pragma once

enum
{
    PS4_UMD_STAT_DRAWS,
    PS4_UMD_STAT_FLUSHES,           /* submissions, for any reason */
    PS4_UMD_STAT_FLUSH_FULL,        /* no room for the next command */
    PS4_UMD_STAT_FLUSH_MAP,         /* Map or Lock */
    PS4_UMD_STAT_FLUSH_UPDATE,      /* UpdateSubresource */
    PS4_UMD_STAT_FLUSH_PRESENT,
    /* The rest are for Direct3D 10 and 11 only. */
    PS4_UMD_STAT_FLUSH_API,         /* Flush of the program or the runtime */
    PS4_UMD_STAT_FLUSH_QUERY,       /* the program reads a query of queued commands */
    PS4_UMD_STAT_FLUSH_CPU,         /* a copy or DrawAuto that needs the CPU */
    PS4_UMD_STAT_FLUSH_DXGI,        /* Blt, buffer rotation, mode set, shared resolve */
    PS4_UMD_STAT_FLUSH_DESTROY,     /* destroyed objects that queued commands use */
    PS4_UMD_STAT_LOCKS,             /* lock calls that may wait for the GPU */
    PS4_UMD_STAT_LOCK_MICROSECONDS,
    PS4_UMD_STAT_DRAW_MICROSECONDS,     /* OpenGL, Direct3D 10 and 11: CPU time in program draws */
    PS4_UMD_STAT_SUBMIT_MICROSECONDS,   /* OpenGL draw escapes or pfnRenderCb */
    PS4_UMD_STAT_PRESENT_MICROSECONDS,  /* SwapBuffers or pfnPresentCb */
    PS4_UMD_STAT_RENAME_SLOTS,          /* Direct3D 10 and 11: new allocations of rename rings */
    PS4_UMD_STAT_HAZARDS,               /* Direct3D 10 and 11: read-after-write callbacks */
    PS4_UMD_STAT_COUNT
};

#ifdef _WIN32

#include <stdio.h>

static volatile LONG Ps4UmdStats[PS4_UMD_STAT_COUNT];
static volatile LONG Ps4UmdStatsPresents;   /* zero: off */
static volatile LONG Ps4UmdStatsPresented;
static volatile LONG Ps4UmdStatsLastTick;

static inline VOID
Ps4UmdStatsAdd(UINT Counter, LONG Value)
{
    if (Ps4UmdStatsPresents != 0)
        InterlockedExchangeAdd(&Ps4UmdStats[Counter], Value);
}

/* Read the setting. Call this for every new device. */
static VOID
Ps4UmdStatsInitialize(VOID)
{
    DWORD Value = 0, Size = sizeof(Value);

    if (RegGetValueA(HKEY_LOCAL_MACHINE,
                     "SYSTEM\\CurrentControlSet\\Services\\ps4gpu\\Parameters",
                     "UmdStatsPresents", RRF_RT_REG_DWORD, NULL, &Value, &Size) != ERROR_SUCCESS ||
        Value > MAXLONG)
        Value = 0;
    if (InterlockedExchange(&Ps4UmdStatsPresents, (LONG)Value) == 0)
        InterlockedExchange(&Ps4UmdStatsLastTick, (LONG)GetTickCount());
}

/* Time a call: pass the result of Begin to one of the End functions. */
static inline LONGLONG
Ps4UmdStatsLockBegin(VOID)
{
    LARGE_INTEGER Now;

    if (Ps4UmdStatsPresents == 0)
        return 0;
    QueryPerformanceCounter(&Now);
    return Now.QuadPart;
}

static inline VOID
Ps4UmdStatsTimeEnd(UINT Counter, LONGLONG Begin)
{
    LARGE_INTEGER Now, Frequency;

    if (Begin == 0)
        return;
    QueryPerformanceCounter(&Now);
    QueryPerformanceFrequency(&Frequency);
    Ps4UmdStatsAdd(Counter, (LONG)((Now.QuadPart - Begin) * 1000000 / Frequency.QuadPart));
}

/* A lock or fence wait that may wait for the GPU. */
static inline VOID
Ps4UmdStatsLockEnd(LONGLONG Begin)
{
    if (Begin == 0)
        return;
    Ps4UmdStatsAdd(PS4_UMD_STAT_LOCKS, 1);
    Ps4UmdStatsTimeEnd(PS4_UMD_STAT_LOCK_MICROSECONDS, Begin);
}

/* Extra goes to the end of the line: empty, or fields with a space before each. */
static VOID
Ps4UmdStatsWrite(const CHAR *Api, const CHAR *Extra)
{
    ULONG Value[PS4_UMD_STAT_COUNT], Known, Milliseconds;
    CHAR Line[1024], Path[MAX_PATH + 40], Image[MAX_PATH];
    const CHAR *Name = Image, *Next;
    DWORD Written, Tick = GetTickCount();
    HANDLE File;
    UINT i, Length;

    Milliseconds = Tick - (DWORD)InterlockedExchange(&Ps4UmdStatsLastTick, (LONG)Tick);
    for (i = 0; i < PS4_UMD_STAT_COUNT; ++i)
        Value[i] = (ULONG)InterlockedExchange(&Ps4UmdStats[i], 0);
    for (Known = 0, i = PS4_UMD_STAT_FLUSH_FULL; i <= PS4_UMD_STAT_FLUSH_DESTROY; ++i)
        Known += Value[i];

    Length = GetModuleFileNameA(NULL, Image, ARRAYSIZE(Image));
    Image[Length < ARRAYSIZE(Image) ? Length : ARRAYSIZE(Image) - 1U] = 0;
    for (Next = Image; *Next != 0; ++Next)
        if (*Next == '\\')
            Name = Next + 1;
    /* Another thread can count between the exchanges above, so guard "other". */
    _snprintf(Line, sizeof(Line) - 1U,
              "ps4umd: %s %.64s pid=%lu ms=%lu presents=%ld draws=%lu flushes=%lu "
              "(full=%lu map=%lu update=%lu present=%lu api=%lu query=%lu cpu=%lu "
              "dxgi=%lu destroy=%lu other=%lu) locks=%lu lock_us=%lu "
              "draw_us=%lu submit_us=%lu present_us=%lu slots=%lu hazards=%lu%.300s\r\n",
              Api, Name, (ULONG)GetCurrentProcessId(), Milliseconds, Ps4UmdStatsPresents,
              Value[PS4_UMD_STAT_DRAWS], Value[PS4_UMD_STAT_FLUSHES],
              Value[PS4_UMD_STAT_FLUSH_FULL], Value[PS4_UMD_STAT_FLUSH_MAP],
              Value[PS4_UMD_STAT_FLUSH_UPDATE], Value[PS4_UMD_STAT_FLUSH_PRESENT],
              Value[PS4_UMD_STAT_FLUSH_API], Value[PS4_UMD_STAT_FLUSH_QUERY],
              Value[PS4_UMD_STAT_FLUSH_CPU],
              Value[PS4_UMD_STAT_FLUSH_DXGI], Value[PS4_UMD_STAT_FLUSH_DESTROY],
              Value[PS4_UMD_STAT_FLUSHES] > Known ? Value[PS4_UMD_STAT_FLUSHES] - Known : 0UL,
              Value[PS4_UMD_STAT_LOCKS], Value[PS4_UMD_STAT_LOCK_MICROSECONDS],
              Value[PS4_UMD_STAT_DRAW_MICROSECONDS], Value[PS4_UMD_STAT_SUBMIT_MICROSECONDS],
              Value[PS4_UMD_STAT_PRESENT_MICROSECONDS], Value[PS4_UMD_STAT_RENAME_SLOTS],
              Value[PS4_UMD_STAT_HAZARDS], Extra);
    Line[sizeof(Line) - 1U] = 0;
    OutputDebugStringA(Line);

    /* Every user may create files there. Without the file the debug output stays. */
    Length = GetWindowsDirectoryA(Path, MAX_PATH);
    if (Length == 0 || Length >= MAX_PATH)
        return;
    _snprintf(Path + Length, sizeof(Path) - Length, "\\Temp\\ps4umd-%s-%lu.log",
              Api, (ULONG)GetCurrentProcessId());
    File = CreateFileA(Path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    (VOID)WriteFile(File, Line, (DWORD)strlen(Line), &Written, NULL);
    CloseHandle(File);
}

/* Count a present. TRUE: write a line now. */
static inline BOOL
Ps4UmdStatsDue(VOID)
{
    const LONG Presents = Ps4UmdStatsPresents;

    return Presents != 0 && (ULONG)InterlockedIncrement(&Ps4UmdStatsPresented) % (ULONG)Presents == 0;
}

/* Call this once for every present, with "d3d9" or "opengl". */
static inline VOID
Ps4UmdStatsPresent(const CHAR *Api)
{
    if (Ps4UmdStatsDue())
        Ps4UmdStatsWrite(Api, "");
}

#else

/* The host tests compile driver functions without the Windows API. */
#define Ps4UmdStatsAdd(Counter, Value) ((void)(Value))
#define Ps4UmdStatsLockBegin() 0
#define Ps4UmdStatsTimeEnd(Counter, Begin) ((void)(Begin))
#define Ps4UmdStatsLockEnd(Begin) ((void)(Begin))

#endif
