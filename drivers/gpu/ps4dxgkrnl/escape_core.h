/*
 * PROJECT:     LiberNT WDDM DirectX Graphics Kernel
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     Host-testable adapterless Wine present-rect escape recognition
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#define DXGK_ESCAPE_WINE_SET_PRESENT_RECT 0x80000001UL

static inline int
DxgkEscapeCoreIsWinePresentRect(
    uintptr_t AdapterHandle,
    uintptr_t DeviceHandle,
    uintptr_t WindowHandle,
    uint32_t Type,
    int HasPrivateData,
    size_t PrivateDataSize,
    size_t RectSize)
{
    return AdapterHandle == 0 &&
           DeviceHandle == 0 &&
           WindowHandle != 0 &&
           Type == DXGK_ESCAPE_WINE_SET_PRESENT_RECT &&
           HasPrivateData != 0 &&
           PrivateDataSize == RectSize;
}
