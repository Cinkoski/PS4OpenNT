/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel declarations needed by the PS4 UVD image test
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#pragma once

#define STATUS_CANCELLED ((NTSTATUS)0xc0000120)

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define __cdecl
#define _In_
#define _In_opt_
#define _In_z_
#define _In_reads_(n)
#define _Out_
#define _Out_opt_
#define _Inout_
#define _In_reads_bytes_(n)
#define _Inout_updates_(n)
#define _Inout_updates_bytes_(n)
#define _Inout_updates_bytes_opt_(n)
#define _Out_writes_(n)
#define _Out_writes_bytes_(n)
#define _Out_writes_bytes_to_(n, written)
#define _IRQL_requires_(irql)
#define _Printf_format_string_

typedef void VOID, *PVOID, *HANDLE;
typedef const char *PCSTR;
typedef const wchar_t *PCWSTR;
typedef int8_t CHAR;
typedef uint8_t UCHAR, *PUCHAR, BOOLEAN, *PBOOLEAN;
typedef UCHAR KIRQL, *PKIRQL;
typedef uint16_t USHORT;
typedef int32_t LONG;
typedef uint32_t ULONG, *PULONG;
typedef uintptr_t ULONG_PTR;
typedef uint64_t ULONGLONG, *PULONGLONG;
typedef int64_t LONGLONG;
#define DECLSPEC_ALIGN(n) _Alignas(n)
static inline LONGLONG InterlockedIncrement64(volatile LONGLONG *Value)
{
    return __atomic_add_fetch(Value, 1, __ATOMIC_SEQ_CST);
}
typedef int32_t NTSTATUS;
typedef size_t SIZE_T;
typedef struct { int Unused; } KMUTEX;
typedef struct _MDL *PMDL;
typedef struct { int64_t QuadPart; } PHYSICAL_ADDRESS;
typedef struct { int64_t QuadPart; } LARGE_INTEGER;
#define KernelMode 0

#define FALSE                       0
#define TRUE                        1
#define PAGE_SIZE                   0x1000UL
#define PASSIVE_LEVEL               0
#define NT_SUCCESS(status)          ((status) >= 0)
#define STATUS_SUCCESS              ((NTSTATUS)0)
#define STATUS_INVALID_PARAMETER    ((NTSTATUS)0xC000000D)
#define STATUS_BUFFER_TOO_SMALL     ((NTSTATUS)0xC0000023)
#define STATUS_OBJECT_NAME_NOT_FOUND ((NTSTATUS)0xC0000034)
#define STATUS_CRC_ERROR            ((NTSTATUS)0xC000003F)
#define STATUS_INVALID_IMAGE_FORMAT ((NTSTATUS)0xC000007B)
#define STATUS_INSUFFICIENT_RESOURCES ((NTSTATUS)0xC000009A)
#define STATUS_DEVICE_NOT_READY     ((NTSTATUS)0xC00000A3)
#define STATUS_IO_TIMEOUT           ((NTSTATUS)0xC00000B5)
#define STATUS_NOT_SUPPORTED        ((NTSTATUS)0xC00000BB)
#define STATUS_INVALID_ADDRESS      ((NTSTATUS)0xC0000141)
#define STATUS_INVALID_DEVICE_STATE ((NTSTATUS)0xC0000184)
#define STATUS_IO_DEVICE_ERROR      ((NTSTATUS)0xC0000185)
#define STATUS_DEVICE_BUSY          ((NTSTATUS)0x80000011)
#define C_ASSERT(condition)         _Static_assert(condition, #condition)
#define NT_ASSERT(condition)        assert(condition)
#define RTL_NUMBER_OF(array)        (sizeof(array) / sizeof((array)[0]))
#define RtlCopyMemory(d, s, n)      memcpy((d), (s), (n))
#define RtlEqualMemory(d, s, n)     (memcmp((d), (s), (n)) == 0)
#define RtlMoveMemory(d, s, n)      memmove((d), (s), (n))
#define RtlZeroMemory(d, n)         memset((d), 0, (n))
#define RtlFillMemory(d, n, v)      memset((d), (v), (n))

int KeGetCurrentIrql(void);
PHYSICAL_ADDRESS MmGetPhysicalAddress(PVOID Address);
void KeMemoryBarrier(void);
void KeStallExecutionProcessor(ULONG Microseconds);
NTSTATUS KeDelayExecutionThread(int Mode, BOOLEAN Alertable, LARGE_INTEGER *Interval);
ULONGLONG KeQueryInterruptTime(void);
ULONG READ_REGISTER_ULONG(volatile ULONG *Register);
void WRITE_REGISTER_ULONG(volatile ULONG *Register, ULONG Value);
ULONG READ_PORT_ULONG(PULONG Port);
void WRITE_PORT_ULONG(PULONG Port, ULONG Value);
ULONG RtlComputeCrc32(ULONG InitialCrc, const UCHAR *Buffer, ULONG Length);
