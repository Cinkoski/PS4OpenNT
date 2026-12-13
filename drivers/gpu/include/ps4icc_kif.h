/*
 * PROJECT:     LiberNT PlayStation 4 Platform Drivers
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Kernel-only ICC transaction interface (\Device\Ps4Icc)
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#include <ntddk.h>

#define PS4ICC_KERNEL_DEVICE_NAME L"\\Device\\Ps4Icc"
#define IOCTL_PS4ICC_TRANSACT \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_ANY_ACCESS)

#define PS4ICC_TRANSACT_MAX_DATA 0x780

typedef struct _PS4ICC_TRANSACT_IN {
    UCHAR Service;
    USHORT Command;
    USHORT DataLength;
    UCHAR Reserved[3];
    UCHAR Data[PS4ICC_TRANSACT_MAX_DATA];
} PS4ICC_TRANSACT_IN, *PPS4ICC_TRANSACT_IN;

typedef struct _PS4ICC_TRANSACT_OUT {
    LONG ReplyLength;
    USHORT ResultCode;
    USHORT Reserved;
    UCHAR Data[PS4ICC_TRANSACT_MAX_DATA];
} PS4ICC_TRANSACT_OUT, *PPS4ICC_TRANSACT_OUT;
