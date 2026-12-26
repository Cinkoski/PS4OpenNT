/* SPDX-License-Identifier: GPL-3.0-or-later */
//go:build ps4probe

#include <windows.h>
#include <tlhelp32.h>

static void report(const char *line)
{
    DWORD written;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, (DWORD)lstrlenA(line), &written, NULL);
}

static void modules(DWORD pid)
{
    char line[1024];
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    MODULEENTRY32W entry;
    DWORD error;

    if (snapshot == INVALID_HANDLE_VALUE)
    {
        wsprintfA(line, "pid=%lu modules_error=%lu\r\n", pid, GetLastError());
        report(line);
        return;
    }
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Module32FirstW(snapshot, &entry); ok; ok = Module32NextW(snapshot, &entry))
    {
        if (!lstrcmpiW(entry.szModule, L"ps4d3d11.dll") ||
            !lstrcmpiW(entry.szModule, L"d3d11.dll") ||
            !lstrcmpiW(entry.szModule, L"vk_swiftshader.dll"))
        {
            wsprintfA(line, "pid=%lu module=%ls\r\n", pid, entry.szExePath);
            report(line);
        }
    }
    error = GetLastError();
    CloseHandle(snapshot);
    if (error != ERROR_NO_MORE_FILES)
    {
        wsprintfA(line, "pid=%lu modules_error=%lu\r\n", pid, error);
        report(line);
    }
}

void startup(void)
{
    char line[1024];
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry;
    DWORD error;

    if (snapshot == INVALID_HANDLE_VALUE)
    {
        wsprintfA(line, "processes_error=%lu\r\n", GetLastError());
        report(line);
        ExitProcess(1);
    }
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
    {
        if (!lstrcmpiW(entry.szExeFile, L"chrome.exe") ||
            !lstrcmpiW(entry.szExeFile, L"steam.exe") ||
            !lstrcmpiW(entry.szExeFile, L"steamwebhelper.exe") ||
            !lstrcmpiW(entry.szExeFile, L"dwm.exe"))
        {
            wsprintfA(line, "pid=%lu parent=%lu name=%ls\r\n",
                      entry.th32ProcessID, entry.th32ParentProcessID, entry.szExeFile);
            report(line);
            modules(entry.th32ProcessID);
        }
    }
    error = GetLastError();
    CloseHandle(snapshot);
    if (error != ERROR_NO_MORE_FILES)
        report("processes_incomplete\r\n");
    ExitProcess(error != ERROR_NO_MORE_FILES);
}
