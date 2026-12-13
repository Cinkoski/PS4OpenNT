/* SPDX-License-Identifier: GPL-2.0-or-later */

#pragma once

/* LiberNT-private KS filter property: snapshot of the software controls on a
 * render connector. Hardware gain is not represented by this property. */
#define STATIC_KSPROPSETID_LiberNTSoftwareVolume \
    0xdf248449, 0xfbad, 0x41ba, {0x8b, 0x4b, 0x62, 0x0e, 0x67, 0x2b, 0xb2, 0x46}
#define KSPROPERTY_LIBERNT_SOFTWARE_VOLUME_STATE 0
#define LIBERNT_SOFTWARE_VOLUME_MIN (-96L * 65536)

typedef struct
{
    LONG Level[2]; /* Signed 16.16 dB */
    ULONG Muted;
} LIBERNT_SOFTWARE_VOLUME;

#ifndef _NTDDK_
#include <math.h>

static inline HANDLE
LiberNTOpenVolumeFilter(WCHAR *Path)
{
    if (Path[0] == '\\' && Path[1] == '?' && Path[2] == '?' && Path[3] == '\\')
        Path[1] = '\\';
    return CreateFileW(Path, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, 0, NULL);
}

static inline BOOL
LiberNTSoftwareVolumeUnsupported(DWORD Error)
{
    return Error == ERROR_NOT_SUPPORTED || Error == ERROR_NOT_FOUND ||
           Error == ERROR_SET_NOT_FOUND || Error == ERROR_INVALID_FUNCTION;
}

static inline BOOL
LiberNTReadSoftwareVolume(HANDLE Filter, LIBERNT_SOFTWARE_VOLUME *State)
{
    static const GUID Set = {STATIC_KSPROPSETID_LiberNTSoftwareVolume};
    KSPROPERTY Property;
    DWORD Bytes;

    Property.Set = Set;
    Property.Id = KSPROPERTY_LIBERNT_SOFTWARE_VOLUME_STATE;
    Property.Flags = KSPROPERTY_TYPE_GET;
    if (!DeviceIoControl(Filter, IOCTL_KS_PROPERTY, &Property, sizeof(Property),
                         State, sizeof(*State), &Bytes, NULL))
        return FALSE;
    if (Bytes != sizeof(*State) ||
        State->Level[0] < LIBERNT_SOFTWARE_VOLUME_MIN || State->Level[0] > 0 ||
        State->Level[1] < LIBERNT_SOFTWARE_VOLUME_MIN || State->Level[1] > 0)
    {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }
    return TRUE;
}

static inline VOID
LiberNTApplySoftwareVolume(const LIBERNT_SOFTWARE_VOLUME *State, BYTE *Data, SIZE_T Frames,
                           WORD Channels, WORD Bits, WORD ValidBits, BOOLEAN FloatingPoint)
{
    double Gain[2], Master;
    ULONG Width = Bits / 8, PaddingScale;
    ULONGLONG Modulus;
    ULONG Channel, Byte;

    if (!Channels || (Bits != 8 && Bits != 16 && Bits != 24 && Bits != 32) ||
        !ValidBits || ValidBits > Bits || (FloatingPoint && Bits != 32))
        return;

    for (Channel = 0; Channel < 2; ++Channel)
    {
        LONG Level = State->Level[Channel];
        Gain[Channel] = State->Muted || Level == LIBERNT_SOFTWARE_VOLUME_MIN ? 0.0 :
                        !Level ? 1.0 : pow(10.0, Level / (20.0 * 65536));
    }
    if (Gain[0] == 1.0 && Gain[1] == 1.0)
        return;

    Master = Gain[0] > Gain[1] ? Gain[0] : Gain[1];
    PaddingScale = 1UL << (Bits - ValidBits);
    Modulus = 1ULL << Bits;
    for (; Frames; --Frames)
    {
        for (Channel = 0; Channel < Channels; ++Channel, Data += Width)
        {
            double Scale = Channels == 1 || Channel >= 2 ? Master : Gain[Channel];
            ULONG Raw = 0;
            LONGLONG Sample;

            if (Scale == 1.0)
                continue;
            if (FloatingPoint)
            {
                float Value;
                RtlCopyMemory(&Value, Data, sizeof(Value));
                Value *= (float)Scale;
                RtlCopyMemory(Data, &Value, sizeof(Value));
                continue;
            }
            for (Byte = 0; Byte < Width; ++Byte)
                Raw |= (ULONG)Data[Byte] << (Byte * 8);
            if (Bits == 8)
                Sample = (LONG)Raw - 128;
            else
                Sample = Raw < Modulus / 2 ? (LONGLONG)Raw : (LONGLONG)Raw - (LONGLONG)Modulus;
            Sample = (LONGLONG)((Sample / PaddingScale) * Scale) * PaddingScale;
            Raw = (ULONG)(Bits == 8 ? Sample + 128 : Sample);
            for (Byte = 0; Byte < Width; ++Byte)
                Data[Byte] = (BYTE)(Raw >> (Byte * 8));
        }
    }
}
#endif
