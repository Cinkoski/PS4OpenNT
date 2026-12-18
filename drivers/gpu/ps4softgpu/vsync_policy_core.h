/*
 * PROJECT:     LiberNT WDDM Software GPU Miniport
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     VSync phase and notification policy
 */

#ifndef _SOFTGPU_VSYNC_POLICY_CORE_H_
#define _SOFTGPU_VSYNC_POLICY_CORE_H_

#include <ntddk.h>

#define SOFTGPU_VSYNC_PERIOD_100NS 166667ULL
#define SOFTGPU_VSYNC_SCANLINE_GRACE_100NS 20000ULL

typedef enum _SOFTGPU_VSYNC_POLICY_STATE
{
    SoftGpuVsyncEnable = 0,
    SoftGpuVsyncDisableKeepPhase = 1,
    SoftGpuVsyncDisableNoPhase = 2
} SOFTGPU_VSYNC_POLICY_STATE;

typedef struct _SOFTGPU_VSYNC_POLICY
{
    BOOLEAN PhaseEnabled;
    BOOLEAN NotificationEnabled;
    BOOLEAN CancelTimer;
} SOFTGPU_VSYNC_POLICY, *PSOFTGPU_VSYNC_POLICY;

FORCEINLINE
BOOLEAN
SoftGpuVsyncEvaluatePolicy(
    _In_ ULONG State,
    _Out_ PSOFTGPU_VSYNC_POLICY Policy)
{
    Policy->PhaseEnabled = FALSE;
    Policy->NotificationEnabled = FALSE;
    Policy->CancelTimer = FALSE;

    switch (State)
    {
        case SoftGpuVsyncEnable:
            Policy->PhaseEnabled = TRUE;
            Policy->NotificationEnabled = TRUE;
            return TRUE;

        case SoftGpuVsyncDisableKeepPhase:
            Policy->PhaseEnabled = TRUE;
            return TRUE;

        case SoftGpuVsyncDisableNoPhase:
            Policy->CancelTimer = TRUE;
            return TRUE;

        default:
            return FALSE;
    }
}

FORCEINLINE
BOOLEAN
SoftGpuVsyncCanDeliverNotification(
    _In_ BOOLEAN PhaseActive,
    _In_ BOOLEAN NotificationEnabled,
    _In_ BOOLEAN NotifyInterruptAvailable,
    _In_ BOOLEAN QueueDpcAvailable)
{
    return PhaseActive && NotificationEnabled &&
           NotifyInterruptAvailable && QueueDpcAvailable;
}

FORCEINLINE
BOOLEAN
SoftGpuVsyncPreparePulse(
    _In_ BOOLEAN Hardware,
    _In_ BOOLEAN CanDeliver,
    _In_ ULONGLONG Now,
    _Inout_ PULONGLONG LastHardware,
    _In_ ULONGLONG LastTimer)
{
    /* Avoid a short interval on recovery; allow several missed edges before falling back. */
    if (Hardware)
    {
        if (CanDeliver && (LastTimer == 0 || Now - LastTimer >= SOFTGPU_VSYNC_PERIOD_100NS / 2))
            return TRUE;

        *LastHardware = Now;
        return FALSE;
    }

    return CanDeliver &&
           (*LastHardware == 0 || Now - *LastHardware >= 4 * SOFTGPU_VSYNC_PERIOD_100NS);
}

FORCEINLINE
BOOLEAN
SoftGpuVsyncInPublishedBlank(
    _In_ ULONGLONG LastHardware,
    _In_ ULONGLONG Now)
{
    return LastHardware != 0 &&
           Now >= LastHardware &&
           Now - LastHardware <= SOFTGPU_VSYNC_SCANLINE_GRACE_100NS;
}

#endif /* _SOFTGPU_VSYNC_POLICY_CORE_H_ */
