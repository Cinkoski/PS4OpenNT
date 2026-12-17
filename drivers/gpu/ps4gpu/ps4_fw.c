/*
 * PROJECT:     LiberNT PlayStation 4 GPU WDDM Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     AMD CIK/Liverpool firmware loader & header parser
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#include <ntifs.h>
#include "ps4_fw.h"
#include "ps4_log.h"

NTSYSAPI
ULONG
NTAPI
RtlComputeCrc32(
    _In_ ULONG InitialCrc,
    _In_ const UCHAR *Buffer,
    _In_ ULONG Length);

#define NDEBUG
#include <debug.h>

#define PS4_FW_POOL_TAG         0x77463450UL /* 'wF4P' */
#define PS4_FW_MAX_FILE_BYTES   (1024UL * 1024UL)
#define PS4_FW_MAX_PATH_CHARS   260UL

NTSTATUS
Ps4FwLoadExpected(
    _In_ PCWSTR FileName,
    _In_ USHORT ExpectedIpVersionMajor,
    _In_ USHORT ExpectedIpVersionMinor,
    _In_ ULONG ExpectedUcodeVersion,
    _Out_ PPS4_FW_IMAGE Image)
{
    WCHAR PathBuf[PS4_FW_MAX_PATH_CHARS];
    UNICODE_STRING PathUs;
    OBJECT_ATTRIBUTES ObjAttr;
    IO_STATUS_BLOCK IoStatus;
    FILE_STANDARD_INFORMATION StdInfo;
    HANDLE FileHandle = NULL;
    PUCHAR RawBuffer = NULL;
    const PS4_COMMON_FW_HEADER *Hdr;
    ULONG DirLen;
    ULONG NameLen;
    ULONG RawSize;
    ULONG TotalRead;
    LARGE_INTEGER ByteOffset;
    NTSTATUS Status;

    if (Image != NULL)
        RtlZeroMemory(Image, sizeof(*Image));

    if (FileName == NULL || FileName[0] == L'\0' || Image == NULL)
        return STATUS_INVALID_PARAMETER;

    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: Ps4FwLoad called at IRQL %u (requires PASSIVE_LEVEL)\n",
                  (unsigned int)KeGetCurrentIrql());
        return STATUS_INVALID_DEVICE_STATE;
    }

    DirLen = (ULONG)(RTL_NUMBER_OF(PS4_FW_DIR_PATH) - 1);
    if (DirLen >= PS4_FW_MAX_PATH_CHARS - 2)
        return STATUS_NAME_TOO_LONG;

    /* Sanitize FileName: reject path separators, drive specifiers, and ".." traversal. */
    NameLen = 0;
    while (FileName[NameLen] != L'\0')
    {
        WCHAR Ch = FileName[NameLen];

        if (DirLen + NameLen >= PS4_FW_MAX_PATH_CHARS - 1)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: firmware path too long for '%ws'\n", FileName);
            return STATUS_NAME_TOO_LONG;
        }

        if (Ch == L'\\' || Ch == L'/' || Ch == L':')
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: rejecting unsafe firmware name '%ws'\n", FileName);
            return STATUS_OBJECT_NAME_INVALID;
        }

        if (Ch == L'.' && FileName[NameLen + 1] == L'.')
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: rejecting traversal firmware name '%ws'\n", FileName);
            return STATUS_OBJECT_NAME_INVALID;
        }

        NameLen++;
    }

    if (NameLen == 0 || (NameLen == 1 && FileName[0] == L'.'))
        return STATUS_OBJECT_NAME_INVALID;

    RtlCopyMemory(PathBuf, PS4_FW_DIR_PATH, DirLen * sizeof(WCHAR));
    RtlCopyMemory(PathBuf + DirLen, FileName, NameLen * sizeof(WCHAR));
    PathBuf[DirLen + NameLen] = L'\0';

    RtlInitUnicodeString(&PathUs, PathBuf);
    InitializeObjectAttributes(&ObjAttr,
                               &PathUs,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    RtlZeroMemory(&IoStatus, sizeof(IoStatus));
    Status = ZwCreateFile(&FileHandle,
                          GENERIC_READ | SYNCHRONIZE,
                          &ObjAttr,
                          &IoStatus,
                          NULL,
                          FILE_ATTRIBUTE_NORMAL,
                          FILE_SHARE_READ,
                          FILE_OPEN,
                          FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                          NULL,
                          0);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: ZwCreateFile(%ws) failed: 0x%08lx\n", PathBuf, (ULONG)Status);
        return Status;
    }

    RtlZeroMemory(&StdInfo, sizeof(StdInfo));
    RtlZeroMemory(&IoStatus, sizeof(IoStatus));
    Status = ZwQueryInformationFile(FileHandle,
                                    &IoStatus,
                                    &StdInfo,
                                    sizeof(StdInfo),
                                    FileStandardInformation);
    if (!NT_SUCCESS(Status))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: ZwQueryInformationFile(%ws) failed: 0x%08lx\n",
                FileName, (ULONG)Status);
        ZwClose(FileHandle);
        return Status;
    }

    if (StdInfo.EndOfFile.QuadPart < (LONGLONG)sizeof(PS4_COMMON_FW_HEADER) ||
        StdInfo.EndOfFile.QuadPart > (LONGLONG)PS4_FW_MAX_FILE_BYTES)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: firmware '%ws' has invalid file size %I64d B\n",
                FileName, StdInfo.EndOfFile.QuadPart);
        ZwClose(FileHandle);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    RawSize = (ULONG)StdInfo.EndOfFile.QuadPart;
    RawBuffer = (PUCHAR)ExAllocatePoolWithTag(NonPagedPool, RawSize, PS4_FW_POOL_TAG);
    if (RawBuffer == NULL)
    {
        ZwClose(FileHandle);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    TotalRead = 0;
    ByteOffset.QuadPart = 0;
    while (TotalRead < RawSize)
    {
        ULONG ChunkRead;

        RtlZeroMemory(&IoStatus, sizeof(IoStatus));
        Status = ZwReadFile(FileHandle,
                            NULL,
                            NULL,
                            NULL,
                            &IoStatus,
                            RawBuffer + TotalRead,
                            RawSize - TotalRead,
                            &ByteOffset,
                            NULL);
        if (!NT_SUCCESS(Status))
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: ZwReadFile(%ws) failed at +%lu/%lu: 0x%08lx\n",
                    FileName, TotalRead, RawSize, (ULONG)Status);
            ExFreePoolWithTag(RawBuffer, PS4_FW_POOL_TAG);
            ZwClose(FileHandle);
            return Status;
        }

        ChunkRead = (ULONG)IoStatus.Information;
        if (ChunkRead == 0 || ChunkRead > RawSize - TotalRead)
        {
            Ps4GpuLog(Ps4GpuLogError, "ps4gpu: short/invalid read on firmware '%ws' (%lu/%lu)\n",
                    FileName, TotalRead, RawSize);
            ExFreePoolWithTag(RawBuffer, PS4_FW_POOL_TAG);
            ZwClose(FileHandle);
            return STATUS_FILE_CORRUPT_ERROR;
        }

        TotalRead += ChunkRead;
        ByteOffset.QuadPart = (LONGLONG)TotalRead;
    }

    ZwClose(FileHandle);
    FileHandle = NULL;

    /* Validate AMD common_firmware_header layout with overflow-safe bounds checks. */
    Hdr = (const PS4_COMMON_FW_HEADER *)RawBuffer;
    if (Hdr->SizeBytes < sizeof(PS4_COMMON_FW_HEADER) ||
        Hdr->SizeBytes != RawSize ||
        Hdr->HeaderSizeBytes < sizeof(PS4_COMMON_FW_HEADER) ||
        Hdr->HeaderSizeBytes > RawSize ||
        Hdr->HeaderVersionMajor != 1 ||
        Hdr->UcodeArrayOffsetBytes < Hdr->HeaderSizeBytes ||
        Hdr->UcodeArrayOffsetBytes > RawSize ||
        Hdr->UcodeSizeBytes == 0 ||
        (Hdr->UcodeSizeBytes & 3UL) != 0 ||
        Hdr->UcodeSizeBytes > RawSize - Hdr->UcodeArrayOffsetBytes ||
        (ExpectedIpVersionMajor != PS4_FW_IP_VERSION_ANY &&
         Hdr->IpVersionMajor != ExpectedIpVersionMajor) ||
        (ExpectedIpVersionMinor != PS4_FW_IP_VERSION_ANY &&
         Hdr->IpVersionMinor != ExpectedIpVersionMinor) ||
        (ExpectedUcodeVersion != PS4_FW_UCODE_VERSION_ANY &&
         Hdr->UcodeVersion != ExpectedUcodeVersion))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: invalid or unexpected firmware header in '%ws' "
                "(raw=%lu size=%lu hdr=%lu ver=%u.%u ip=%u.%u ucode=0x%lx expected-ip=%u.%u expected-ucode=0x%lx uoff=%lu usz=%lu)\n",
                FileName,
                RawSize,
                Hdr->SizeBytes,
                Hdr->HeaderSizeBytes,
                (unsigned int)Hdr->HeaderVersionMajor,
                (unsigned int)Hdr->HeaderVersionMinor,
                (unsigned int)Hdr->IpVersionMajor,
                (unsigned int)Hdr->IpVersionMinor,
                Hdr->UcodeVersion,
                (unsigned int)ExpectedIpVersionMajor,
                (unsigned int)ExpectedIpVersionMinor,
                ExpectedUcodeVersion,
                Hdr->UcodeArrayOffsetBytes,
                Hdr->UcodeSizeBytes);
        ExFreePoolWithTag(RawBuffer, PS4_FW_POOL_TAG);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    if (Hdr->HeaderSizeBytes == sizeof(*Hdr) &&
        RtlComputeCrc32(0, RawBuffer + Hdr->UcodeArrayOffsetBytes, Hdr->UcodeSizeBytes) != Hdr->Crc32)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: firmware payload CRC32 mismatch in '%ws'\n", FileName);
        ExFreePoolWithTag(RawBuffer, PS4_FW_POOL_TAG);
        return STATUS_CRC_ERROR;
    }

    Image->RawBuffer = RawBuffer;
    Image->RawSize = RawSize;
    Image->Header = Hdr;
    Image->Payload = RawBuffer + Hdr->UcodeArrayOffsetBytes;
    Image->PayloadSize = Hdr->UcodeSizeBytes;
    Image->UcodeVersion = Hdr->UcodeVersion;
    if (Hdr->HeaderSizeBytes >= sizeof(PS4_COMMON_FW_HEADER) + sizeof(ULONG))
        Image->FeatureVersion = *(const ULONG *)(RawBuffer + sizeof(PS4_COMMON_FW_HEADER));
    else
        Image->FeatureVersion = 0;

    Ps4GpuLog(Ps4GpuLogTrace, "ps4gpu: loaded firmware %ws (%lu B, hdr=%lu B v%u.%u, ip=%u.%u, "
            "ucode=0x%lx feat=%lu, payload=%lu B @ +%lu)\n",
            FileName,
            RawSize,
            Hdr->HeaderSizeBytes,
            (unsigned int)Hdr->HeaderVersionMajor,
            (unsigned int)Hdr->HeaderVersionMinor,
            (unsigned int)Hdr->IpVersionMajor,
            (unsigned int)Hdr->IpVersionMinor,
            Image->UcodeVersion,
            Image->FeatureVersion,
            Image->PayloadSize,
            Hdr->UcodeArrayOffsetBytes);

    return STATUS_SUCCESS;
}

NTSTATUS
Ps4FwLoadPinned(
    _In_ const PS4_FW_PIN *Pin,
    _In_ BOOLEAN LegalConsentGranted,
    _Out_ PPS4_FW_IMAGE Image)
{
    UCHAR Digest[PS4_FW_SHA256_BYTES];
    NTSTATUS Status;

    if (Image != NULL)
        RtlZeroMemory(Image, sizeof(*Image));
    if (Pin == NULL || Pin->FileName == NULL || Image == NULL)
        return STATUS_INVALID_PARAMETER;
    if (!LegalConsentGranted)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: external firmware '%ws' is blocked without explicit legal consent\n",
                  Pin->FileName);
        return STATUS_ACCESS_DENIED;
    }

    Status = Ps4FwLoadExpected(Pin->FileName,
                               Pin->ExpectedIpVersionMajor,
                               Pin->ExpectedIpVersionMinor,
                               Pin->ExpectedUcodeVersion,
                               Image);
    if (!NT_SUCCESS(Status))
        return Status;
    if (Image->RawSize != Pin->ExpectedFileBytes ||
        Image->Header->UcodeArrayOffsetBytes != Pin->ExpectedPayloadOffset ||
        Image->PayloadSize != Pin->ExpectedPayloadBytes ||
        Image->Header->Crc32 != Pin->ExpectedPayloadCrc32)
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: pinned firmware '%ws' metadata does not match\n",
                  Pin->FileName);
        Ps4FwFree(Image);
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    Ps4FwSha256(Image->RawBuffer, Image->RawSize, Digest);
    if (RtlCompareMemory(Digest, Pin->Sha256, sizeof(Digest)) != sizeof(Digest))
    {
        Ps4GpuLog(Ps4GpuLogError, "ps4gpu: pinned firmware '%ws' SHA-256 does not match\n",
                  Pin->FileName);
        RtlSecureZeroMemory(Digest, sizeof(Digest));
        Ps4FwFree(Image);
        return STATUS_CRC_ERROR;
    }
    RtlSecureZeroMemory(Digest, sizeof(Digest));
    return STATUS_SUCCESS;
}

NTSTATUS
Ps4FwLoad(
    _In_ PCWSTR FileName,
    _Out_ PPS4_FW_IMAGE Image)
{
    return Ps4FwLoadExpected(FileName,
                             PS4_FW_IP_VERSION_ANY,
                             PS4_FW_IP_VERSION_ANY,
                             PS4_FW_UCODE_VERSION_ANY,
                             Image);
}

VOID
Ps4FwFree(
    _Inout_ PPS4_FW_IMAGE Image)
{
    if (Image == NULL)
        return;

    if (Image->RawBuffer != NULL)
        ExFreePoolWithTag(Image->RawBuffer, PS4_FW_POOL_TAG);

    RtlZeroMemory(Image, sizeof(*Image));
}
