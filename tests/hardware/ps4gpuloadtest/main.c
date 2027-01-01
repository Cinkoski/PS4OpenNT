/*
 * PROJECT:     PS4OpenNT desktop load test
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Runs ordinary desktop work in the console session and checks what it shows
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */
#include "load.h"

#include <sddl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN64
#define ARCH "x64"
#else
#define ARCH "x86"
#endif

enum { RESULT_PASS, RESULT_FAIL, RESULT_NOT_RUN, RESULT_HANG, RESULT_NO_PIPE };
enum { HANG_TIME = 60, MIN_RATE = 10 };

static const struct { const char *Name; void (*Run)(SCENE *); BOOL Animated; } Scenes[] =
{
    {"idle", Idle, FALSE},
    {"window_drag", WindowDrag, TRUE},
    {"scroll", Scroll, TRUE},
    {"d3d9_present", Present9, TRUE},
    {"d3d11_present", Present11, TRUE},
};

static HANDLE Log = INVALID_HANDLE_VALUE;
static const char *ChildPipe; /* Set in the process that another one started. */
static const char *volatile Running;
static volatile LONG LastBeat;
static double TicksPerMillisecond;

static void Write(const char *Text, DWORD Length)
{
    DWORD Written;

    if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), Text, Length, &Written, NULL) && ChildPipe != NULL)
        TerminateProcess(GetCurrentProcess(), RESULT_NOT_RUN); /* Nobody waits for the result. */
    if (Log != INVALID_HANDLE_VALUE)
        WriteFile(Log, Text, Length, &Written, NULL);
}

void Print(const char *Format, ...)
{
    char Line[640];
    va_list Args;
    int Length;

    va_start(Args, Format);
    Length = _vsnprintf(Line, sizeof(Line) - 2, Format, Args);
    va_end(Args);
    if (Length < 0 || Length > (int)sizeof(Line) - 2)
        Length = sizeof(Line) - 2;
    Line[Length++] = '\r';
    Line[Length++] = '\n';
    Write(Line, Length);
}

/* ------------------------------------------------------------- scenes -- */

double Now(void)
{
    LARGE_INTEGER Ticks;

    QueryPerformanceCounter(&Ticks);
    return Ticks.QuadPart / TicksPerMillisecond;
}

void SceneError(SCENE *Scene, const char *Format, ...)
{
    va_list Args;

    if (Scene->Error[0] != 0)
        return;
    va_start(Args, Format);
    _vsnprintf(Scene->Error, sizeof(Scene->Error) - 1, Format, Args);
    va_end(Args);
}

BOOL NextFrame(SCENE *Scene)
{
    const double Time = Now();

    InterlockedExchange(&LastBeat, (LONG)GetTickCount());
    if (Scene->LastFrame != 0)
    {
        ++Scene->Frames;
        Scene->Longest = max(Scene->Longest, Time - Scene->LastFrame);
    }
    Scene->LastFrame = Time;
    if (Time - Scene->LastReport >= 10000)
    {
        Print("  after %.0f s: %u frames in the last %.0f s", (Time - Scene->Begun) / 1000,
              Scene->Frames - Scene->ReportedFrames, (Time - Scene->LastReport) / 1000);
        Scene->LastReport = Time;
        Scene->ReportedFrames = Scene->Frames;
    }
    return Scene->Error[0] == 0 && Time - Scene->Begun < Scene->Milliseconds;
}

BOOL CheckDue(SCENE *Scene, DWORD Interval)
{
    InterlockedExchange(&LastBeat, (LONG)GetTickCount());
    if (Now() - Scene->LastCheck < Interval)
        return FALSE;
    Scene->LastCheck = Now();
    return TRUE;
}

void CheckDone(SCENE *Scene, double Begun)
{
    const double Time = Now();

    Scene->Paused += Time - Begun;
    Scene->LastFrame += Time - Begun;
    Scene->LastCheck = Time;
}

static DWORD WINAPI Watchdog(void *Unused)
{
    (void)Unused;
    for (;;)
    {
        const char *Name = Running;

        Sleep(1000);
        if (Name != NULL && Name == Running && (LONG)GetTickCount() - LastBeat > HANG_TIME * 1000)
        {
            Print("FAIL %s: hang, no progress for %d s; stopping here", Name, HANG_TIME);
            TerminateProcess(GetCurrentProcess(), RESULT_HANG);
        }
    }
    return 0;
}

static int RunScene(UINT Index, UINT Seconds)
{
    const char *Name = Scenes[Index].Name;
    SCENE Scene;
    double Rate;
    int Result = RESULT_PASS;

    ZeroMemory(&Scene, sizeof(Scene));
    Scene.Name = Name;
    Scene.Milliseconds = Seconds * 1000;
    Print("RUN  %s", Name);
    InterlockedExchange(&LastBeat, (LONG)GetTickCount());
    Running = Name;
    Scene.Begun = Scene.LastCheck = Scene.LastReport = Now();
    Scenes[Index].Run(&Scene);
    Running = NULL;

    Rate = Scene.Frames * 1000.0 / max(Now() - Scene.Begun - Scene.Paused, 1);
    if (Scenes[Index].Animated && Rate < MIN_RATE)
        SceneError(&Scene, "only %.1f frames per second", Rate);
    if (Scene.Error[0] != 0)
    {
        Print("FAIL %s: %s", Name, Scene.Error);
        Result = Scene.Lost ? RESULT_HANG : RESULT_FAIL;
    }
    else if (!Scenes[Index].Animated)
        Print("PASS %s (%u pictures after pauses, longest %.0f ms)", Name, Scene.Frames, Scene.Longest);
    else if (Scene.Images != 0)
        Print("PASS %s (%u frames, %.1f per second, longest %.0f ms, %u back buffers right)", Name, Scene.Frames,
              Rate, Scene.Longest, Scene.Images);
    else
        Print("PASS %s (%u frames, %.1f per second, longest %.0f ms)", Name, Scene.Frames, Rate, Scene.Longest);

    if (Scene.ScreenError[0] != 0)
    {
        Print("FAIL %s_screen: %s", Name, Scene.ScreenError);
        Result = max(Result, RESULT_FAIL);
    }
    else if (!ScreenReadable || Scene.ScreenChecks == 0)
        Print("SKIP %s_screen: %s", Name, ScreenReadable ? "the scene ended too early" : "the screen cannot be read");
    else
        Print("PASS %s_screen (right %u times)", Name, Scene.ScreenChecks);
    return Result;
}

static int RunScenes(const BOOL *Selected, UINT Seconds)
{
    int Result = RESULT_PASS;
    UINT i;

    if (!PrepareDesktop())
        return RESULT_NOT_RUN;
    CloseHandle(CreateThread(NULL, 0, Watchdog, NULL, 0, NULL));
    for (i = 0; i < ARRAYSIZE(Scenes) && Result != RESULT_HANG; ++i)
        if (Selected[i])
        {
            const int SceneResult = RunScene(i, Seconds);

            Result = max(Result, SceneResult);
        }
    if (Result == RESULT_HANG)
        Print("Stopped: another GPU timeout could end in a blue screen");
    return Result;
}

/* ----------------------------------------------------- console session -- */

/* Creates the pipe for the output. Only this process reads, and only the user of Token writes. */
static HANDLE CreateOutputPipe(HANDLE Token, const char *Name)
{
    SECURITY_ATTRIBUTES Security = {sizeof(Security), NULL, FALSE};
    union { TOKEN_USER User; BYTE Bytes[256]; } Info;
    HANDLE Pipe = INVALID_HANDLE_VALUE;
    char Descriptor[256], *Sid = NULL;
    DWORD Length;

    if (!GetTokenInformation(Token, TokenUser, &Info, sizeof(Info), &Length) ||
        !ConvertSidToStringSidA(Info.User.User.Sid, &Sid))
        return INVALID_HANDLE_VALUE;
    /* SYNCHRONIZE | FILE_READ_ATTRIBUTES | FILE_WRITE_DATA, without the right to add instances. */
    _snprintf(Descriptor, sizeof(Descriptor), "D:P(A;;0x100082;;;%s)", Sid);
    Descriptor[sizeof(Descriptor) - 1] = 0;
    LocalFree(Sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(Descriptor, SDDL_REVISION_1,
                                                              &Security.lpSecurityDescriptor, NULL))
        return INVALID_HANDLE_VALUE;
    Pipe = CreateNamedPipeA(Name, PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 65536,
                            0, &Security);
    LocalFree(Security.lpSecurityDescriptor);
    return Pipe;
}

/* The other end. Handles are not inherited across sessions, so the child opens it by name. */
static BOOL OpenOutputPipe(const char *Name)
{
    HANDLE Pipe = CreateFileA(Name, FILE_WRITE_DATA | SYNCHRONIZE, 0, NULL, OPEN_EXISTING,
                              SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, NULL);

    return Pipe != INVALID_HANDLE_VALUE && SetStdHandle(STD_OUTPUT_HANDLE, Pipe);
}

/* Starts Command on the desktop of the user of the session. Only LocalSystem may do that. */
static BOOL StartInSession(DWORD Session, char *Command, const char *PipeName, HANDLE *Output,
                           PROCESS_INFORMATION *Process)
{
    HMODULE Wts = LoadLibraryA("wtsapi32.dll"), UserEnv = LoadLibraryA("userenv.dll");
    BOOL (WINAPI *QueryUserToken)(ULONG, HANDLE *) =
        Wts ? (BOOL (WINAPI *)(ULONG, HANDLE *))(void *)GetProcAddress(Wts, "WTSQueryUserToken") : NULL;
    BOOL (WINAPI *CreateEnvironment)(void **, HANDLE, BOOL) =
        UserEnv ? (BOOL (WINAPI *)(void **, HANDLE, BOOL))(void *)GetProcAddress(UserEnv, "CreateEnvironmentBlock")
                : NULL;
    BOOL (WINAPI *DestroyEnvironment)(void *) =
        UserEnv ? (BOOL (WINAPI *)(void *))(void *)GetProcAddress(UserEnv, "DestroyEnvironmentBlock") : NULL;
    static char Desktop[] = "winsta0\\default";
    STARTUPINFOA Startup;
    void *Environment = NULL;
    HANDLE Token = NULL;
    BOOL Started = FALSE;

    if (QueryUserToken == NULL || !QueryUserToken(Session, &Token))
    {
        const DWORD Error = QueryUserToken ? GetLastError() : ERROR_PROC_NOT_FOUND;

        Print("FATAL: cannot use session %lu, error %lu: %s", Session, Error,
              Error == ERROR_NO_TOKEN ? "nobody is signed in" :
              Error == ERROR_PRIVILEGE_NOT_HELD ? "run this as LocalSystem or in the session itself" :
              "no token of its user");
        return FALSE;
    }
    *Output = CreateOutputPipe(Token, PipeName);
    if (*Output == INVALID_HANDLE_VALUE)
    {
        Print("FATAL: no pipe for session %lu, error %lu", Session, GetLastError());
        CloseHandle(Token);
        return FALSE;
    }
    if (CreateEnvironment != NULL && !CreateEnvironment(&Environment, Token, FALSE))
        Environment = NULL;
    ZeroMemory(&Startup, sizeof(Startup));
    Startup.cb = sizeof(Startup);
    Startup.lpDesktop = Desktop;
    Started = CreateProcessAsUserA(Token, NULL, Command, NULL, NULL, FALSE,
                                   CREATE_NO_WINDOW | (Environment ? CREATE_UNICODE_ENVIRONMENT : 0),
                                   Environment, NULL, &Startup, Process);
    if (!Started)
        Print("FATAL: cannot start a process in session %lu, error %lu", Session, GetLastError());
    if (Environment != NULL && DestroyEnvironment != NULL)
        DestroyEnvironment(Environment);
    CloseHandle(Token);
    return Started;
}

/* Copies what the process has written. Returns FALSE when there was nothing. */
static BOOL Relay(HANDLE Output)
{
    char Buffer[1024];
    DWORD Available = 0, Length;

    if (!PeekNamedPipe(Output, NULL, 0, NULL, &Available, NULL) || Available == 0 ||
        !ReadFile(Output, Buffer, min(Available, sizeof(Buffer)), &Length, NULL) || Length == 0)
        return FALSE;
    Write(Buffer, Length);
    return TRUE;
}

/*
 * Runs Command in the session and returns its exit code. No job object ties the two together,
 * because a job must not hold processes of another session. The child ends when its pipe breaks.
 */
static int RunInSession(DWORD Session, char *Command, const char *PipeName, DWORD Milliseconds)
{
    PROCESS_INFORMATION Process;
    HANDLE Output;
    const DWORD Begun = GetTickCount();
    DWORD Code = RESULT_NOT_RUN;

    if (!StartInSession(Session, Command, PipeName, &Output, &Process))
        return RESULT_NOT_RUN;
    while (WaitForSingleObject(Process.hProcess, 50) == WAIT_TIMEOUT)
    {
        while (Relay(Output))
            ;
        if (GetTickCount() - Begun > Milliseconds)
        {
            Print("FAIL ps4gpuloadtest: hang, no progress: not finished after %lu s", Milliseconds / 1000);
            TerminateProcess(Process.hProcess, RESULT_HANG);
            WaitForSingleObject(Process.hProcess, 5000);
            return RESULT_HANG;
        }
    }
    while (Relay(Output))
        ;
    GetExitCodeProcess(Process.hProcess, &Code);
    if (Code > RESULT_HANG)
        Print("FAIL ps4gpuloadtest: the process in session %lu ended with 0x%08lx%s", Session, Code,
              Code == RESULT_NO_PIPE ? ", it could not open the pipe" : "");
    return (int)Code;
}

static int Usage(void)
{
    UINT i;

    Print("ps4gpuloadtest [-seconds N] [scene]...\r\n"
          "Runs each scene for 30 s in the session of the console. Scenes:");
    for (i = 0; i < ARRAYSIZE(Scenes); ++i)
        Print("  %s", Scenes[i].Name);
    return RESULT_NOT_RUN;
}

int main(int argc, char **argv)
{
    BOOL Selected[ARRAYSIZE(Scenes)] = {FALSE}, Any = FALSE;
    char Command[MAX_PATH + 256], PipeName[64];
    DWORD Session = 0, Active = WTSGetActiveConsoleSessionId();
    LARGE_INTEGER Frequency;
    UINT Seconds = 30, Count = 0, i;
    int Arg, Length, Result;

    for (Arg = 1; Arg < argc; ++Arg)
    {
        for (i = 0; i < ARRAYSIZE(Scenes) && strcmp(argv[Arg], Scenes[i].Name); ++i)
            ;
        if (i < ARRAYSIZE(Scenes))
            Selected[i] = Any = TRUE;
        else if (!strcmp(argv[Arg], "-child") && Arg + 1 < argc)
            ChildPipe = argv[++Arg]; /* Started by another ps4gpuloadtest, which has the log. */
        else if (strcmp(argv[Arg], "-seconds") || ++Arg == argc || (Seconds = atoi(argv[Arg])) < 2 || Seconds > 3600)
            return Usage();
    }
    sprintf(PipeName, "\\\\.\\pipe\\ps4gpuloadtest-%lu-%lu", GetCurrentProcessId(), GetTickCount());
    Length = (int)GetModuleFileNameA(NULL, Command + 1, MAX_PATH) + 1;
    Command[0] = '"';
    Length += sprintf(Command + Length, "\" -child %s -seconds %u", PipeName, Seconds);
    for (i = 0; i < ARRAYSIZE(Scenes); ++i)
    {
        Selected[i] |= !Any;
        if (Selected[i])
        {
            ++Count;
            Length += sprintf(Command + Length, " %s", Scenes[i].Name);
        }
    }

    QueryPerformanceFrequency(&Frequency);
    TicksPerMillisecond = Frequency.QuadPart / 1000.0;
    if (ChildPipe != NULL)
        return OpenOutputPipe(ChildPipe) ? RunScenes(Selected, Seconds) : RESULT_NO_PIPE;
    CreateDirectoryA("C:\\PS4-Tests", NULL);
    Log = CreateFileA("C:\\PS4-Tests\\ps4gpuloadtest-" ARCH ".log", FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS,
                      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    Print("ps4gpuloadtest " ARCH ", %u scenes of %u s, from session %lu in session %lu", Count, Seconds, Session, Active);
    if (Active == ~0UL)
    {
        Print("FATAL: no session on the console");
        Result = RESULT_NOT_RUN;
    }
    else if (Session == Active)
        Result = RunScenes(Selected, Seconds);
    else
        Result = RunInSession(Active, Command, PipeName, (Count * (Seconds + 2 * HANG_TIME) + HANG_TIME) * 1000);
    Print("SUMMARY %s", Result == RESULT_PASS ? "OK" : Result == RESULT_FAIL ? "FAILED" :
          Result == RESULT_HANG ? "HANG" : "NOT RUN");
    if (Log != INVALID_HANDLE_VALUE)
        CloseHandle(Log);
    return Result;
}
