/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

/* Kernel-only contract between the PS4 reboot path, dxgkrnl and ps4gpu. */
#define PS4_WARM_DMA_DEVICE L"\\Device\\DxgKrnl"
#define IOCTL_PS4_WARM_DMA_QUERY CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB91, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_PS4_WARM_DMA_QUIESCE CTL_CODE(FILE_DEVICE_UNKNOWN, 0xB92, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define PS4_WARM_DMA_INTERFACE_GUID {0xf33d5c39, 0x01bd, 0x4619, {0xac, 0x76, 0x77, 0x06, 0x93, 0x47, 0x10, 0x92}}
#define PS4_WARM_DMA_INTERFACE_VERSION 1

/* Not exported through PnP. The caller owns the KMD call for the entire use. */
typedef struct _PS4_WARM_DMA_INTERFACE
{
    INTERFACE Header;
    NTSTATUS (NTAPI *Quiesce)(_In_ PVOID Context);
} PS4_WARM_DMA_INTERFACE;
