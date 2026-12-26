/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef struct _PAIR
{
    WCHAR Source[MAX_PATH];
    WCHAR Destination[MAX_PATH];
} PAIR;

static BOOL
ContainsParentPath(const WCHAR *Path)
{
    const WCHAR *Slash;

    for (Slash = Path; *Slash != L'\0'; ++Slash)
    {
        if ((Slash[0] == L'\\' || Slash[0] == L'/') &&
            Slash[1] == L'.' && Slash[2] == L'.' &&
            (Slash[3] == L'\\' || Slash[3] == L'/' || Slash[3] == L'\0'))
            return TRUE;
    }
    return FALSE;
}

static BOOL
ValidRemotePath(const WCHAR *Path)
{
    if (Path[0] == L'\0' || Path[1] != L':' || Path[2] != L'\\' ||
        ContainsParentPath(Path))
    {
        return FALSE;
    }
    return (Path[0] == L'C' || Path[0] == L'c' ||
            Path[0] == L'D' || Path[0] == L'd') &&
           wcslen(Path) < MAX_PATH;
}

static BOOL
ValidStagePath(const WCHAR *Path)
{
    return ValidRemotePath(Path) &&
           (wcsstr(Path, L":\\PS4-Tests\\LiberNTLiveDeploy-") != NULL ||
            wcsstr(Path, L":\\LiberNTLiveDeploy-") != NULL);
}

static BOOL
ConvertPath(const char *Input, WCHAR *Output)
{
    int Length = MultiByteToWideChar(CP_ACP, 0, Input, -1, Output, MAX_PATH);
    return Length != 0 && ValidRemotePath(Output);
}

static int
QueuePairs(const WCHAR *ListPath)
{
    static const WCHAR SessionManager[] =
        L"SYSTEM\\CurrentControlSet\\Control\\Session Manager";
    static const WCHAR PendingName[] = L"PendingFileRenameOperations";
    FILE *List = NULL;
    PAIR *Pairs = NULL;
    WCHAR NtSource[MAX_PATH + 4], NtDestination[MAX_PATH + 5];
    WCHAR *Value = NULL;
    size_t PairCount = 0, PairCapacity = 0, ValueCount = 0, ValueCapacity = 0;
    size_t Index, Length;
    char Line[2 * MAX_PATH + 8], *Tab;
    HKEY Key = NULL;
    DWORD Type = 0, Size = 0;
    LONG Result;
    int ExitCode = 1;

    List = _wfopen(ListPath, L"rb");
    if (List == NULL)
    {
        fprintf(stderr, "Cannot open queue list: %lu\n", GetLastError());
        return 1;
    }

    while (fgets(Line, sizeof(Line), List) != NULL)
    {
        Length = strlen(Line);
        while (Length != 0 &&
               (Line[Length - 1] == '\r' || Line[Length - 1] == '\n'))
        {
            Line[--Length] = '\0';
        }
        if (Length == 0 || Line[0] == '#')
            continue;
        Tab = strchr(Line, '\t');
        if (Tab == NULL || strchr(Tab + 1, '\t') != NULL)
        {
            fprintf(stderr, "Invalid queue line %Iu\n", PairCount + 1);
            goto Cleanup;
        }
        *Tab++ = '\0';
        if (PairCount == PairCapacity)
        {
            PAIR *NewPairs;
            size_t NewCapacity = PairCapacity ? PairCapacity * 2 : 64;

            NewPairs = realloc(Pairs, NewCapacity * sizeof(*Pairs));
            if (NewPairs == NULL)
            {
                fprintf(stderr, "Out of memory reading queue\n");
                goto Cleanup;
            }
            Pairs = NewPairs;
            PairCapacity = NewCapacity;
        }
        if (!ConvertPath(Line, Pairs[PairCount].Source) ||
            !ValidStagePath(Pairs[PairCount].Source) ||
            !ConvertPath(Tab, Pairs[PairCount].Destination) ||
            GetFileAttributesW(Pairs[PairCount].Source) == INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW(Pairs[PairCount].Destination) == INVALID_FILE_ATTRIBUTES)
        {
            fprintf(stderr, "Unsafe or missing queue path on line %Iu\n",
                    PairCount + 1);
            goto Cleanup;
        }
        ++PairCount;
    }
    if (ferror(List) || PairCount == 0)
    {
        fprintf(stderr, "Empty or unreadable queue\n");
        goto Cleanup;
    }
    fclose(List);
    List = NULL;

    Result = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SessionManager, 0,
                           KEY_QUERY_VALUE | KEY_SET_VALUE, &Key);
    if (Result != ERROR_SUCCESS)
    {
        fprintf(stderr, "Cannot open Session Manager: %lu\n", (DWORD)Result);
        goto Cleanup;
    }
    Result = RegQueryValueExW(Key, PendingName, NULL, &Type, NULL, &Size);
    if (Result == ERROR_SUCCESS)
    {
        fprintf(stderr, "PendingFileRenameOperations is not empty\n");
        goto Cleanup;
    }
    if (Result != ERROR_FILE_NOT_FOUND)
    {
        fprintf(stderr, "Cannot inspect pending renames: %lu\n", (DWORD)Result);
        goto Cleanup;
    }

    for (Index = 0; Index < PairCount; ++Index)
    {
        swprintf_s(NtSource, sizeof(NtSource) / sizeof(NtSource[0]), L"\\??\\%s",
                   Pairs[Index].Source);
        swprintf_s(NtDestination, sizeof(NtDestination) / sizeof(NtDestination[0]), L"!\\??\\%s",
                   Pairs[Index].Destination);
        Length = ValueCount + wcslen(NtSource) + 1 +
                 wcslen(NtDestination) + 1 + 1;
        if (Length > ValueCapacity)
        {
            WCHAR *NewValue;
            size_t NewCapacity = Length + 256;

            NewValue = realloc(Value, NewCapacity * sizeof(*Value));
            if (NewValue == NULL)
            {
                fprintf(stderr, "Out of memory building pending renames\n");
                goto Cleanup;
            }
            Value = NewValue;
            ValueCapacity = NewCapacity;
        }
        wcscpy(Value + ValueCount, NtSource);
        ValueCount += wcslen(NtSource) + 1;
        wcscpy(Value + ValueCount, NtDestination);
        ValueCount += wcslen(NtDestination) + 1;
    }
    Value[ValueCount++] = L'\0';

    Result = RegSetValueExW(Key, PendingName, 0, REG_MULTI_SZ,
                            (const BYTE *)Value,
                            (DWORD)(ValueCount * sizeof(*Value)));
    if (Result != ERROR_SUCCESS)
    {
        fprintf(stderr, "Cannot queue pending renames: %lu\n", (DWORD)Result);
        goto Cleanup;
    }
    printf("QUEUE_READY entries=%Iu\n", PairCount);
    ExitCode = 0;

Cleanup:
    if (List != NULL)
        fclose(List);
    if (Key != NULL)
        RegCloseKey(Key);
    free(Value);
    free(Pairs);
    return ExitCode;
}

int
main(int argc, char **argv)
{
    WCHAR ListPath[MAX_PATH];

    if (argc != 3 || strcmp(argv[1], "queue") != 0 ||
        !ConvertPath(argv[2], ListPath))
    {
        fprintf(stderr, "Usage: ps4liveupdate queue C:\\\\PS4-Tests\\\\LiberNTLiveDeploy-...\\\\pairs.txt\n");
        return 1;
    }
    if (!ValidStagePath(ListPath))
    {
        fprintf(stderr, "Queue list must be in a LiberNTLiveDeploy stage directory\n");
        return 1;
    }
    return QueuePairs(ListPath);
}
