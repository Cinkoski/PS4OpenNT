/*
 * PROJECT:     LiberNT PlayStation 4 ICC / Hardware Monitor Driver
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Shared kernel/user-mode IOCTL interface for ps4icc.sys
 * COPYRIGHT:   Copyright 2026 LiberNT Project
 */

#pragma once

#ifndef _PS4ICC_H_
#define _PS4ICC_H_

#ifdef _NTDDK_
#include <devioctl.h>
#else
#include <winioctl.h>
#endif

#define PS4ICC_DEVICE_NAME       L"\\Device\\Ps4Icc"
#define PS4ICC_SYMLINK_NAME      L"\\DosDevices\\Ps4Icc"
#define PS4ICC_WIN32_PATH        L"\\\\.\\Ps4Icc"

#define PS4ICC_ABI_VERSION       1

/* Strict safety bounds for EMC PID target temperature (degrees Celsius) */
#define PS4_FAN_TEMP_MIN_C       45
#define PS4_FAN_TEMP_MAX_C       79
#define PS4_FAN_TEMP_DEFAULT_C   79

#define FILE_DEVICE_PS4ICC       0x8054

#define IOCTL_PS4_GET_INFO \
    CTL_CODE(FILE_DEVICE_PS4ICC, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_PS4_GET_TEMPS \
    CTL_CODE(FILE_DEVICE_PS4ICC, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_PS4_GET_FAN \
    CTL_CODE(FILE_DEVICE_PS4ICC, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_PS4_SET_FAN \
    CTL_CODE(FILE_DEVICE_PS4ICC, 0x803, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_PS4_SET_LED \
    CTL_CODE(FILE_DEVICE_PS4ICC, 0x804, METHOD_BUFFERED, FILE_WRITE_ACCESS)

/* PS4_ICC_INFO.Flags */
#define PS4_INFO_FLAG_ICC_OK     0x00000001UL
#define PS4_INFO_FLAG_CPU_SENSOR 0x00000002UL
#define PS4_INFO_FLAG_GPU_SENSOR 0x00000004UL
#define PS4_INFO_FLAG_EMC_SENSOR 0x00000008UL
#define PS4_INFO_FLAG_FAN_CTRL   0x00000010UL
#define PS4_INFO_FLAG_LED_CTRL   0x00000020UL

/* PS4_ICC_TEMPS.ValidMask */
#define PS4_TEMP_VALID_CPU       0x00000001UL
#define PS4_TEMP_VALID_GPU       0x00000002UL
#define PS4_TEMP_VALID_EMC       0x00000004UL
#define PS4_TEMP_VALID_EMC_EXT   0x00000008UL

/* PS4_ICC_TEMPS.GpuSource */
#define PS4_GPU_SRC_NONE         0UL
#define PS4_GPU_SRC_APU_SMC      1UL /* SMC indirect 0xC0300E0C (CIK APU) */
#define PS4_GPU_SRC_MULT_THERM   2UL /* SMC indirect 0xC0300014 (CG_MULT_THERMAL_STATUS) */

/* PS4_ICC_FAN_STATE.Flags */
#define PS4_FAN_FLAG_CFG_VALID   0x00000001UL
#define PS4_FAN_FLAG_STAT_VALID  0x00000002UL
#define PS4_FAN_FLAG_AUTO        0x00000004UL
#define PS4_FAN_FLAG_RPM_VALID   0x00000008UL

/* PS4_ICC_FAN_SET.Mode */
#define PS4_FAN_MODE_AUTO        0UL /* Restore factory EMC PID threshold */
#define PS4_FAN_MODE_TARGET_TEMP 1UL /* Set EMC PID target temperature (45..79 C) */

/* PS4_ICC_LED_SET.Mode */
#define PS4_LED_OFF              0UL
#define PS4_LED_WHITE            1UL
#define PS4_LED_BLUE             2UL
#define PS4_LED_ORANGE           3UL
#define PS4_LED_PURPLE           4UL
#define PS4_LED_WHITE_BLUE       5UL
#define PS4_LED_ORANGE_BLUE      6UL
#define PS4_LED_ORANGE_WHITE     7UL
#define PS4_LED_PULSE_ORANGE     8UL
#define PS4_LED_BLINK_WHITE      9UL
#define PS4_LED_BLINK_BLUE       10UL
#define PS4_LED_MODE_MAX         10UL

typedef struct _PS4_ICC_INFO
{
    ULONG Version;
    ULONG Flags;
    USHORT SouthbridgeDeviceId;
    USHORT CpuSensorDeviceId;
    USHORT GpuDeviceId;
    UCHAR FactoryFanThresholdC;
    UCHAR FwVersionLength;
    UCHAR FwVersion[16];
    ULONGLONG IccRegsPhys;
    ULONGLONG SpmPhys;
    ULONGLONG GpuBar5Phys;
} PS4_ICC_INFO, *PPS4_ICC_INFO;

typedef struct _PS4_ICC_TEMPS
{
    ULONG ValidMask;
    LONG CpuTempMilliC;
    LONG GpuTempMilliC;
    LONG EmcTempMilliC;
    LONG EmcExtTempMilliC;
    ULONG GpuSource;
    ULONG RawCpuF3xA4;
    ULONG RawGpuApuSmc;
    ULONG RawGpuMultTherm;
    LONG RawEmc0A08Status;
    ULONG RawEmc0A08Rpm16_16;
    UCHAR RawEmc0A08Duty;
    UCHAR Reserved[3];
    UCHAR RawEmc0B01[8];
} PS4_ICC_TEMPS, *PPS4_ICC_TEMPS;

typedef struct _PS4_ICC_FAN_STATE
{
    ULONG Flags;
    UCHAR TargetTempC;
    UCHAR FactoryTempC;
    UCHAR MinSafeTempC;
    UCHAR MaxSafeTempC;
    UCHAR DutyRaw;
    UCHAR Reserved[3];
    ULONG Rpm;
    ULONG RawConfigLen;
    UCHAR RawConfig[64];
} PS4_ICC_FAN_STATE, *PPS4_ICC_FAN_STATE;

typedef struct _PS4_ICC_FAN_SET
{
    ULONG Mode;
    UCHAR TargetTempC;
    UCHAR Reserved[3];
} PS4_ICC_FAN_SET, *PPS4_ICC_FAN_SET;

typedef struct _PS4_ICC_LED_SET
{
    ULONG Mode;
} PS4_ICC_LED_SET, *PPS4_ICC_LED_SET;

#endif /* _PS4ICC_H_ */
