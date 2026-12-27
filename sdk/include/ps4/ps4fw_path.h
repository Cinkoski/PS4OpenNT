/*
 * PROJECT:     PS4OpenNT
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Locate user-supplied firmware in \FW on the system volume
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#pragma once

/* Include ntddk.h, ntifs.h or wdm.h first. */

#define PS4_FW_VOLUME_DIRECTORY     L"\\FW\\"
#define PS4_FW_PATH_CHARS           260UL

/*
 * Turn the target of the \SystemRoot link, for example
 * "\ArcName\multi(0)disk(0)rdisk(0)partition(2)\Windows", into
 * "\ArcName\multi(0)disk(0)rdisk(0)partition(2)\FW\<FileName>" in place.
 * No drive letter is involved: letters may not exist yet when a driver starts.
 */
static __inline
BOOLEAN
Ps4FwBuildVolumePath(
    PWSTR Path,
    ULONG PathChars,
    ULONG TargetChars,
    PCWSTR FileName)
{
    static const WCHAR Directory[] = PS4_FW_VOLUME_DIRECTORY;
    ULONG Length = TargetChars;
    ULONG Separators = 0;
    ULONG Index;

    if (Length == 0 || Length >= PathChars || Path[0] != L'\\' || FileName[0] == L'\0')
        return FALSE;

    while (Length != 0 && Path[Length - 1] == L'\\')
        Length--;
    while (Length != 0 && Path[Length - 1] != L'\\')
        Length--;
    while (Length != 0 && Path[Length - 1] == L'\\')
        Length--;

    /* At least "\<namespace>\<volume>" must be left. */
    for (Index = 0; Index < Length; Index++)
    {
        if (Path[Index] == L'\\')
            Separators++;
    }
    if (Separators < 2)
        return FALSE;

    for (Index = 0; Directory[Index] != L'\0'; Index++)
    {
        if (Length >= PathChars - 1)
            return FALSE;
        Path[Length++] = Directory[Index];
    }
    for (Index = 0; FileName[Index] != L'\0'; Index++)
    {
        if (Length >= PathChars - 1)
            return FALSE;
        Path[Length++] = FileName[Index];
    }
    Path[Length] = L'\0';
    return TRUE;
}

static __inline
PCWSTR
Ps4FwFileName(
    PCWSTR Path)
{
    PCWSTR Name = Path;

    for (; *Path != L'\0'; Path++)
    {
        if (*Path == L'\\')
            Name = Path + 1;
    }
    return Name;
}

static __inline
NTSTATUS
Ps4FwOpenPath(
    PCWSTR Path,
    PHANDLE FileHandle)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;

    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes,
                               &Name,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    return ZwCreateFile(FileHandle,
                        GENERIC_READ | SYNCHRONIZE,
                        &Attributes,
                        &IoStatus,
                        NULL,
                        FILE_ATTRIBUTE_NORMAL,
                        FILE_SHARE_READ,
                        FILE_OPEN,
                        FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                        NULL,
                        0);
}

/*
 * Open a firmware file for synchronous reading at PASSIVE_LEVEL. \FW on the
 * system volume is searched first, using the file name of LegacyPath, then
 * LegacyPath itself. The caller validates the content, so a damaged file in
 * \FW is reported and never silently replaced by the legacy copy.
 */
static __inline
NTSTATUS
Ps4FwOpenFile(
    PCWSTR LegacyPath,
    PHANDLE FileHandle)
{
    UNICODE_STRING LinkName;
    UNICODE_STRING Target;
    OBJECT_ATTRIBUTES Attributes;
    WCHAR Path[PS4_FW_PATH_CHARS];
    HANDLE LinkHandle;
    NTSTATUS Status;

    *FileHandle = NULL;
    RtlInitUnicodeString(&LinkName, L"\\SystemRoot");
    InitializeObjectAttributes(&Attributes,
                               &LinkName,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwOpenSymbolicLinkObject(&LinkHandle, GENERIC_READ, &Attributes);
    if (NT_SUCCESS(Status))
    {
        Target.Buffer = Path;
        Target.Length = 0;
        Target.MaximumLength = sizeof(Path) - sizeof(WCHAR);
        Status = ZwQuerySymbolicLinkObject(LinkHandle, &Target, NULL);
        ZwClose(LinkHandle);
    }
    if (NT_SUCCESS(Status))
    {
        if (Ps4FwBuildVolumePath(Path,
                                 PS4_FW_PATH_CHARS,
                                 Target.Length / sizeof(WCHAR),
                                 Ps4FwFileName(LegacyPath)))
        {
            Status = Ps4FwOpenPath(Path, FileHandle);
        }
        else
        {
            Status = STATUS_OBJECT_PATH_INVALID;
        }
    }

    if (!NT_SUCCESS(Status) && NT_SUCCESS(Ps4FwOpenPath(LegacyPath, FileHandle)))
        Status = STATUS_SUCCESS;
    return Status;
}
