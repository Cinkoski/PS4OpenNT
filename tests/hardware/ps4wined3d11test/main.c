/*
 * PROJECT:     PS4OpenNT run of Wine's Direct3D 11 tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Command line and log; runs each test in a process of its own
 * COPYRIGHT:   Copyright 2027 PS4OpenNT contributors
 */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include "select.h"
#include "wine.h"

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

#define LOG_PATH "C:\\PS4-Tests\\ps4wined3d11test-" ARCH ".log"
/* A check in a loop can fail thousands of times. The result has the count. */
#define MAX_LINES 30

typedef struct
{
    char Line[400];
    UINT Length, Lines;
    char Failure[240];      /* the first failed check */
    char Last[240];
    char Lost[240];         /* the line that shows the loss of the device */
    BOOL HasResult;
    WINE_RESULT Result;
} OUTPUT;

static HANDLE Log = INVALID_HANDLE_VALUE;
static DWORD Timeout = 60;

/* A crash or a hang must not lose a line, so each one goes to the disk. */
static void Print(const char *Format, ...)
{
    char Line[800];
    va_list Args;
    DWORD Written;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Line, sizeof(Line) - 2, Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Line) - 2)
        Length = sizeof(Line) - 2;
    Line[Length++] = '\r';
    Line[Length++] = '\n';
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Line, Length, &Written, NULL);
    if (Log != INVALID_HANDLE_VALUE)
    {
        WriteFile(Log, Line, Length, &Written, NULL);
        FlushFileBuffers(Log);
    }
}

static void EndLine(OUTPUT *Output)
{
    WINE_RESULT *Result = &Output->Result;

    Output->Line[Output->Length] = 0;
    Output->Length = 0;
    if (!Output->Line[0])
        return;
    if (sscanf(Output->Line, RESULT_FORMAT, &Result->Good, &Result->Bad, &Result->Skips) == 3)
    {
        Output->HasResult = TRUE;
        return;
    }
    strncpy(Output->Last, Output->Line, sizeof(Output->Last) - 1);
    if (!Output->Failure[0] && strstr(Output->Line, "Test failed: "))
        strcpy(Output->Failure, Output->Last);
    /* DXGI_ERROR_DEVICE_REMOVED, _HUNG and _RESET: the driver was reset after a hang. */
    if (!Output->Lost[0] && (strstr(Output->Line, "0x887a0005") || strstr(Output->Line, "0x887a0006") ||
                             strstr(Output->Line, "0x887a0007")))
        strcpy(Output->Lost, Output->Last);
    /* The indentation keeps these lines apart from the results. */
    if (Output->Lines++ < MAX_LINES)
        Print("  %s", Output->Line);
}

static void AddOutput(OUTPUT *Output, const char *Bytes, DWORD Count)
{
    for (; Count; --Count, ++Bytes)
    {
        if (*Bytes == '\n')
            EndLine(Output);
        else if (*Bytes != '\r' && Output->Length < sizeof(Output->Line) - 1)
            Output->Line[Output->Length++] = *Bytes;
    }
}

/* A job that ends its processes, also those that a test starts, when its handle closes. */
static HANDLE NewJob(void)
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits = {{{{0}}}};
    HANDLE Job = CreateJobObjectA(NULL, NULL);

    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (Job && !SetInformationJobObject(Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)))
    {
        CloseHandle(Job);
        return NULL;
    }
    return Job;
}

/* Run this program again with one argument. Return FALSE after a hang or the loss of the device. */
static BOOL RunProcess(const char *Argument, OUTPUT *Output, DWORD *ExitCode)
{
    SECURITY_ATTRIBUTES Inherit = {sizeof(Inherit), NULL, TRUE};
    STARTUPINFOA Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Process;
    char Path[MAX_PATH], Command[MAX_PATH + 100], Bytes[1024];
    DWORD Start = GetTickCount(), Available, Count;
    HANDLE Read, Write, Job;
    BOOL Ended = FALSE;

    memset(Output, 0, sizeof(*Output));
    *ExitCode = EXIT_NOT_TESTED;
    GetModuleFileNameA(NULL, Path, sizeof(Path));
    _snprintf(Command, sizeof(Command), "\"%s\" -run %s", Path, Argument);
    if (!CreatePipe(&Read, &Write, &Inherit, 0))
    {
        Print("  cannot create a pipe (error %lu)", GetLastError());
        return TRUE;
    }
    SetHandleInformation(Read, HANDLE_FLAG_INHERIT, 0);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdOutput = Startup.hStdError = Write;
    if (!CreateProcessA(Path, Command, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &Startup, &Process))
    {
        Print("  cannot start %s (error %lu)", Path, GetLastError());
        CloseHandle(Write);
        CloseHandle(Read);
        return TRUE;
    }
    CloseHandle(Write);
    Job = NewJob();
    if (!Job || !AssignProcessToJobObject(Job, Process.hProcess))
    {
        Print("  cannot put the process into a job (error %lu)", GetLastError());
        TerminateProcess(Process.hProcess, EXIT_NOT_TESTED);
    }
    else
        ResumeThread(Process.hThread);
    for (;;)
    {
        /* Look first if it has ended, so that nothing it wrote before is lost. */
        Ended = WaitForSingleObject(Process.hProcess, 20) == WAIT_OBJECT_0;
        while (PeekNamedPipe(Read, NULL, 0, NULL, &Available, NULL) && Available &&
               ReadFile(Read, Bytes, sizeof(Bytes), &Count, NULL))
        {
            AddOutput(Output, Bytes, Count);
            if (Output->Lost[0] || GetTickCount() - Start > Timeout * 1000)
                break;
        }
        if (Ended || Output->Lost[0] || GetTickCount() - Start > Timeout * 1000)
            break;
    }
    EndLine(Output);
    if (Output->Lines > MAX_LINES)
        Print("  and %u more lines", Output->Lines - MAX_LINES);
    if (Ended)
        GetExitCodeProcess(Process.hProcess, ExitCode);
    if (Job)
        CloseHandle(Job);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    CloseHandle(Read);
    return Ended && !Output->Lost[0];
}

/* Several hangs within a minute end in a blue screen, so nothing runs after one. */
static void PrintHang(const char *Name, const OUTPUT *Output)
{
    if (Output->Lost[0])
        Print("FAIL %s: GPU timeout, the device was lost; stopping here; %s", Name, Output->Lost);
    else
        Print("FAIL %s: hang, no progress: still running after %lu s; stopping here", Name, Timeout);
}

/* The process that RunProcess() started. */
static int RunChild(int argc, char **argv)
{
    WINE_RESULT Result;

    if (!strcmp(argv[2], "device"))
        return DescribeDevice() ? EXIT_OK : EXIT_NOT_TESTED;
    if (!RunWineTest(argc, argv, argv[2], &Result))
        return EXIT_NOT_TESTED;
    printf(RESULT_FORMAT "\n", Result.Good, Result.Bad, Result.Skips);
    return Result.Bad ? EXIT_FAILURES : EXIT_OK;
}

/* Return PASSED, FAILED or SKIPPED, or -1 after a hang. */
static int RunTest(const char *Name)
{
    static OUTPUT Output;
    const WINE_RESULT *Result = &Output.Result;
    DWORD Start = GetTickCount(), ExitCode;

    Print("RUN  %s", Name);
    if (!RunProcess(Name, &Output, &ExitCode))
    {
        PrintHang(Name, &Output);
        Print("To continue: run the other tests by name, or all but this one with -skip %s", Name);
        return -1;
    }
    if (!IsComplete(Output.HasResult, Result->Bad, ExitCode))
    {
        Print("FAIL %s: the process ended with code 0x%08lx; last line: %s", Name, ExitCode,
              Output.Last[0] ? Output.Last : "none");
        return FAILED;
    }
    switch (Verdict(Result->Good, Result->Bad, Result->Skips))
    {
        case PASSED:
            Print("PASS %s (%lu ms, %ld checks, %ld parts skipped)", Name, GetTickCount() - Start,
                  Result->Good, Result->Skips);
            return PASSED;
        case SKIPPED:
            Print("SKIP %s: %s", Name, Output.Last);
            return SKIPPED;
        default:
            Print("FAIL %s: %ld of %ld checks failed; first: %s", Name, Result->Bad, Result->Good + Result->Bad,
                  Output.Failure[0] ? Output.Failure : Output.Last);
            return FAILED;
    }
}

static void Usage(void)
{
    printf("ps4wined3d11test [-skip TEST] [-timeout SECONDS] [-list] [TEST ...]\n\n"
           "Runs Direct3D 11 tests of Wine, each in a process of its own. Without names it runs\n"
           "those that -list marks with *; the others can hang the GPU. TEST may end with *.\n");
}

int main(int argc, char **argv)
{
    static OUTPUT Output;
    const char *Names[64], *Skips[64];
    UINT NameCount = 0, SkipCount = 0, Count[3] = {0}, i;
    BOOL List = FALSE;
    SYSTEMTIME Now;
    DWORD ExitCode;
    int Outcome;

    if (argc == 3 && !strcmp(argv[1], "-run"))
        return RunChild(argc, argv);
    if (argc == 3 && !strcmp(argv[1], "d3d11") && !strcmp(argv[2], "test_create_device_child"))
        return RunWineChild(argc, argv);
    for (i = 1; i < (UINT)argc; ++i)
    {
        const char *Value = i + 1 < (UINT)argc ? argv[i + 1] : NULL;

        if (argv[i][0] != '-' && NameCount < ARRAYSIZE(Names))
            Names[NameCount++] = argv[i];
        else if (!strcmp(argv[i], "-skip") && Value && SkipCount < ARRAYSIZE(Skips))
            Skips[SkipCount++] = argv[++i];
        else if (!strcmp(argv[i], "-timeout") && Value && atoi(Value) > 0)
            Timeout = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-list"))
            List = TRUE;
        else
        {
            Usage();
            return strcmp(argv[i], "-help") ? EXIT_NOT_TESTED : EXIT_OK;
        }
    }
    if (List)
    {
        for (i = 0; i < WineTestCount; ++i)
            printf("%c %s\n", WineTests[i].IsDefault ? '*' : ' ', WineTests[i].Name);
        return EXIT_OK;
    }

    CreateDirectoryA("C:\\PS4-Tests", NULL);
    Log = CreateFileA(LOG_PATH, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    GetLocalTime(&Now);
    Print("=== ps4wined3d11test " ARCH ", %04u-%02u-%02u %02u:%02u:%02u ===",
          Now.wYear, Now.wMonth, Now.wDay, Now.wHour, Now.wMinute, Now.wSecond);
    if (Log == INVALID_HANDLE_VALUE)
        Print("Log: cannot write " LOG_PATH);
    if (!RunProcess("device", &Output, &ExitCode))
    {
        PrintHang("(device creation)", &Output);
        return EXIT_HANG;
    }
    if (ExitCode != EXIT_OK)
    {
        Print("FATAL: no Direct3D 11 hardware device (code 0x%08lx)", ExitCode);
        return EXIT_NOT_TESTED;
    }

    for (i = 0; i < WineTestCount; ++i)
    {
        if (!Selected(Names, NameCount, Skips, SkipCount, WineTests[i].Name, WineTests[i].IsDefault))
            continue;
        Outcome = RunTest(WineTests[i].Name);
        if (Outcome < 0)
            return EXIT_HANG;
        ++Count[Outcome];
    }
    Print("SUMMARY %s: %u passed, %u failed, %u skipped",
          Count[FAILED] ? "FAIL" : Count[PASSED] ? "OK" : "NOTHING PASSED",
          Count[PASSED], Count[FAILED], Count[SKIPPED]);
    if (Count[PASSED] + Count[FAILED] + Count[SKIPPED] == 0)
    {
        Print("No such test; see -list");
        return EXIT_NOT_TESTED;
    }
    return Count[FAILED] ? EXIT_FAILURES : EXIT_OK;
}
