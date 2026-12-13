/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the Direct3D compositor recovery policy
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */
#include <apitest.h>
#include <windows.h>
#include "../../../../base/system/dwm/gpuretry.h"

START_TEST(gpu_retry)
{
    ULONG BusyRetries = 0, Index;

    ok_int(DwmGpuRetryDelay(0), 200);
    ok_int(DwmGpuRetryDelay(1), 400);
    ok_int(DwmGpuRetryDelay(5), 6400);
    ok_int(DwmGpuRetryDelay(6), 12800);
    ok_int(DwmGpuRetryDelay(7), 12800);
    ok_int(DwmGpuRetryDelay(~0UL), 12800);
    ok_int(DwmGpuRetryDue(1199, 1000, 0), FALSE);
    ok_int(DwmGpuRetryDue(1200, 1000, 0), TRUE);
    ok_int(DwmGpuRetryDue(1399, 1000, 1), FALSE);
    ok_int(DwmGpuRetryDue(1400, 1000, 1), TRUE);
    ok_int(DwmGpuRetryDue(100, 0xFFFFFFFFu - 50, 0), FALSE);
    ok_int(DwmGpuRetryDue(150, 0xFFFFFFFFu - 50, 0), TRUE);

    ok_int(DwmGpuPresentOutcome(DXGI_ERROR_WAS_STILL_DRAWING, FALSE, &BusyRetries), DWM_GPU_FAILED);
    for (Index = 0; Index < DWM_GPU_PRESENT_RETRY_LIMIT; ++Index)
        ok_int(DwmGpuPresentOutcome(DXGI_ERROR_WAS_STILL_DRAWING, TRUE, &BusyRetries), DWM_GPU_RETRY);
    ok_int(DwmGpuPresentOutcome(DXGI_ERROR_WAS_STILL_DRAWING, TRUE, &BusyRetries), DWM_GPU_FAILED);

    BusyRetries = DWM_GPU_PRESENT_RETRY_LIMIT;
    ok_int(DwmGpuPresentOutcome(S_OK, TRUE, &BusyRetries), DWM_GPU_COMPLETE);
    ok_int(DwmGpuPresentOutcome(DXGI_ERROR_WAS_STILL_DRAWING, TRUE, &BusyRetries), DWM_GPU_RETRY);
    ok_int(DwmGpuPresentOutcome(DXGI_STATUS_OCCLUDED, TRUE, &BusyRetries), DWM_GPU_DEFERRED);
    ok_int(DwmGpuPresentOutcome(DXGI_ERROR_DEVICE_REMOVED, TRUE, &BusyRetries), DWM_GPU_FAILED);
}
