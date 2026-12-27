/*
 * PROJECT:     PS4OpenNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Verify that firmware is looked up in \FW on the system volume
 * COPYRIGHT:   Copyright 2026 PS4OpenNT contributors
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Built with -fshort-wchar, so L"" literals are UTF-16 as in the kernel. */
typedef __WCHAR_TYPE__ WCHAR;
typedef WCHAR *PWSTR;
typedef const WCHAR *PCWSTR;
typedef uint32_t ULONG, *PULONG;
typedef uint16_t USHORT;
typedef unsigned char BOOLEAN;
typedef int32_t NTSTATUS;
typedef void *HANDLE, **PHANDLE;
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } UNICODE_STRING, *PUNICODE_STRING;
typedef struct { PUNICODE_STRING Name; } OBJECT_ATTRIBUTES;
typedef struct { int Unused; } IO_STATUS_BLOCK;

#define TRUE 1
#define FALSE 0
#define __inline inline
#define NT_SUCCESS(Status) ((Status) >= 0)
#define STATUS_SUCCESS 0
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034)
#define STATUS_OBJECT_PATH_INVALID ((NTSTATUS)0xC0000039)
#define STATUS_BUFFER_TOO_SMALL ((NTSTATUS)0xC0000023)
#define OBJ_CASE_INSENSITIVE 0
#define OBJ_KERNEL_HANDLE 0
#define GENERIC_READ 0
#define SYNCHRONIZE 0
#define FILE_ATTRIBUTE_NORMAL 0
#define FILE_SHARE_READ 0
#define FILE_OPEN 0
#define FILE_SYNCHRONOUS_IO_NONALERT 0
#define FILE_NON_DIRECTORY_FILE 0
#define InitializeObjectAttributes(a, n, f, r, s) ((a)->Name = (n))
#define ZwCreateFile(Handle, Access, Attributes, IoStatus, ...) \
    ((void)(IoStatus), OpenFile(Handle, Attributes))

static PCWSTR LinkTarget, FirstFile, SecondFile;
static int Opens, Links, Failures;

#define CHECK(Condition) \
    do { if (!(Condition)) { printf("line %d: %s\n", __LINE__, #Condition); Failures++; } } while (0)

static ULONG Length(PCWSTR Text)
{
    ULONG Count = 0;
    while (Text[Count] != 0)
        Count++;
    return Count;
}

static int Same(PCWSTR Left, PCWSTR Right)
{
    return Length(Left) == Length(Right) && memcmp(Left, Right, Length(Left) * sizeof(WCHAR)) == 0;
}

static void RtlInitUnicodeString(PUNICODE_STRING Name, PCWSTR Text)
{
    Name->Buffer = (PWSTR)Text;
    Name->Length = (USHORT)(Length(Text) * sizeof(WCHAR));
}

static NTSTATUS ZwOpenSymbolicLinkObject(PHANDLE Handle, ULONG Access, OBJECT_ATTRIBUTES *Attributes)
{
    (void)Access;
    CHECK(Same(Attributes->Name->Buffer, L"\\SystemRoot"));
    if (LinkTarget == NULL)
        return STATUS_OBJECT_NAME_NOT_FOUND;
    *Handle = &Links;
    Links++;
    return STATUS_SUCCESS;
}

static NTSTATUS ZwQuerySymbolicLinkObject(HANDLE Handle, PUNICODE_STRING Target, PULONG Returned)
{
    ULONG Bytes = Length(LinkTarget) * sizeof(WCHAR);

    (void)Handle;
    (void)Returned;
    if (Bytes > Target->MaximumLength)
        return STATUS_BUFFER_TOO_SMALL;
    memcpy(Target->Buffer, LinkTarget, Bytes); /* No terminator, like the kernel. */
    Target->Length = (USHORT)Bytes;
    return STATUS_SUCCESS;
}

static NTSTATUS ZwClose(HANDLE Handle)
{
    CHECK(Handle == &Links);
    Links--;
    return STATUS_SUCCESS;
}

static NTSTATUS OpenFile(PHANDLE Handle, OBJECT_ATTRIBUTES *Attributes)
{
    PCWSTR Path = Attributes->Name->Buffer;

    Opens++;
    if ((FirstFile != NULL && Same(Path, FirstFile)) || (SecondFile != NULL && Same(Path, SecondFile)))
    {
        *Handle = (HANDLE)(uintptr_t)(FirstFile != NULL && Same(Path, FirstFile) ? 1 : 2);
        return STATUS_SUCCESS;
    }
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

#include <ps4/ps4fw_path.h>

#define LEGACY L"\\SystemRoot\\System32\\drivers\\amdgpu\\a.bin"

static uintptr_t Open(PCWSTR Target, PCWSTR First, PCWSTR Second, int ExpectedOpens)
{
    HANDLE Handle = &Failures;
    NTSTATUS Status;

    LinkTarget = Target;
    FirstFile = First;
    SecondFile = Second;
    Opens = 0;
    Status = Ps4FwOpenFile(LEGACY, &Handle);
    CHECK(Links == 0);
    CHECK(Opens == ExpectedOpens);
    CHECK(NT_SUCCESS(Status) == (Handle != NULL));
    return (uintptr_t)Handle;
}

int main(void)
{
    static WCHAR Long[300];
    PCWSTR Disk = L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(2)\\Windows";
    PCWSTR New = L"\\ArcName\\multi(0)disk(0)rdisk(0)partition(2)\\FW\\a.bin";
    ULONG Index;

    /* C:\FW wins over the legacy directory, which is the fallback. */
    CHECK(Open(Disk, New, LEGACY, 1) == 1);
    CHECK(Open(Disk, New, NULL, 1) == 1);
    CHECK(Open(Disk, NULL, LEGACY, 2) == 2);
    CHECK(Open(Disk, NULL, NULL, 2) == 0);

    CHECK(Open(L"\\ArcName\\ramdisk(0)\\Windows\\", L"\\ArcName\\ramdisk(0)\\FW\\a.bin", NULL, 1) == 1);
    CHECK(Open(L"\\Device\\HarddiskVolume2\\Windows", L"\\Device\\HarddiskVolume2\\FW\\a.bin", NULL, 1) == 1);

    /* Without a usable link target only the legacy path is tried. */
    CHECK(Open(NULL, New, LEGACY, 1) == 2);
    CHECK(Open(L"", New, LEGACY, 1) == 2);
    CHECK(Open(L"\\\\", New, LEGACY, 1) == 2);
    CHECK(Open(L"Windows", New, LEGACY, 1) == 2);
    CHECK(Open(L"\\ArcName\\ramdisk(0)", New, LEGACY, 1) == 2);

    /* Every target length up to and past the buffer stays inside it. */
    for (Index = 0; Index < 299; Index++)
        Long[Index] = Index % 8 == 0 ? L'\\' : L'x';
    for (Index = 299; Index > 0; Index--)
    {
        HANDLE Handle;

        Long[Index] = 0;
        LinkTarget = Long;
        FirstFile = SecondFile = NULL;
        CHECK(!NT_SUCCESS(Ps4FwOpenFile(LEGACY, &Handle)));
    }

    CHECK(Same(Ps4FwFileName(LEGACY), L"a.bin"));
    CHECK(Same(Ps4FwFileName(L"b.bin"), L"b.bin"));
    if (Failures == 0)
        puts("PASS: firmware is looked up in \\FW on the system volume");
    return Failures != 0;
}
