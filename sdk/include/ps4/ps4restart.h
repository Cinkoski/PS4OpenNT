/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#define PS4_WARMBOOT_GUID {0x6bab65d1, 0xf7ab, 0x4d7a, {0xb2, 0x6a, 0x6d, 0x38, 0x14, 0x5e, 0xc3, 0x97}}
#define PS4_WARMBOOT_GUID_STRING L"{6BAB65D1-F7AB-4D7A-B26A-6D38145EC397}"
#define PS4_WARMBOOT_CAPABILITY L"LiberNTWarmBoot"
#define PS4_WARMBOOT_KERNEL L"LiberNTWarmBootKernel"
#define PS4_WARMBOOT_REQUEST L"LiberNTWarmBootRequest"
#define PS4_WARMBOOT_VERSION 1

typedef struct _PS4_WARMBOOT_REQUEST_V1
{
    ULONG Version;
    ULONG ProcessId;
    ULONG ThreadId;
} PS4_WARMBOOT_REQUEST_V1;
