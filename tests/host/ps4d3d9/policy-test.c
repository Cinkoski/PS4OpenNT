/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ps4d3d9_policy.h"

#include <stdio.h>

#define CHECK(Condition) \
    do { if (!(Condition)) { \
        fprintf(stderr, "failed: %s at line %d\n", #Condition, __LINE__); \
        return 1; \
    } } while (0)

int main(void)
{
    PS4D3D9_RESOURCE_LAYOUT Layout = {0};

    CHECK(Ps4D3d9DeviceIdSupported(0x1002u, 0x9923u));
    CHECK(Ps4D3d9DeviceIdSupported(0x1002u, 0x9924u));
    CHECK(!Ps4D3d9DeviceIdSupported(0x1002u, 0x9920u));
    CHECK(!Ps4D3d9DeviceIdSupported(0x10deu, 0x9923u));

    CHECK(Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX));
    CHECK(Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_SOFTWARE_VERTEX));
    CHECK(Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_MIXED_VERTEX));
    CHECK(Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX |
        PS4D3D9_CREATE_PUREDEVICE));
    CHECK(!Ps4D3d9CreateFlagsValid(0u));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX |
        PS4D3D9_CREATE_SOFTWARE_VERTEX));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_SOFTWARE_VERTEX |
        PS4D3D9_CREATE_PUREDEVICE));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_PUREDEVICE));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX | 0x1u));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX | 0x8u));
    CHECK(!Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX | 0x1000u));
    CHECK(Ps4D3d9CreateFlagsValid(
        PS4D3D9_CREATE_HARDWARE_VERTEX |
        PS4D3D9_CREATE_FPU_PRESERVE |
        PS4D3D9_CREATE_MULTITHREADED));
    CHECK(Ps4D3d9PresentParametersValid(
        0u, 1, 0,
        PS4D3D9_PRESENT_INTERVAL_DEFAULT, 0u));
    CHECK(Ps4D3d9PresentParametersValid(
        PS4D3D9_PRESENT_DISCARD_DEPTHSTENCIL,
        1, 1, PS4D3D9_PRESENT_INTERVAL_ONE, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        PS4D3D9_PRESENT_DISCARD_DEPTHSTENCIL,
        1, 0, PS4D3D9_PRESENT_INTERVAL_DEFAULT, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        0x8u, 1, 0,
        PS4D3D9_PRESENT_INTERVAL_DEFAULT, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        0x80000000u, 1, 0,
        PS4D3D9_PRESENT_INTERVAL_DEFAULT, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        PS4D3D9_PRESENT_NOAUTOROTATE, 1, 0,
        PS4D3D9_PRESENT_INTERVAL_DEFAULT, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        0u, 1, 0, 2u, 0u));
    CHECK(!Ps4D3d9PresentParametersValid(
        0u, 1, 0,
        PS4D3D9_PRESENT_INTERVAL_DEFAULT, 60u));

    CHECK(Ps4D3d9PlanResource(
        1920u, 1080u, 1u, 4u, 1u, 0, 1, &Layout));
    CHECK(Layout.RowPitch >= 1920u * 4u);
    CHECK((Layout.RowPitch & (PS4D3D9_SURFACE_ALIGNMENT - 1u)) == 0);
    CHECK(Layout.StorageBytes <= PS4D3D9_MAX_RESOURCE_BYTES);
    CHECK(Layout.StorageBytes > 0);
    CHECK((Layout.StorageBytes & (PS4D3D9_PAGE_SIZE - 1u)) == 0);

    CHECK(Ps4D3d9PlanResource(
        1024u, 1024u, 1u, 8u, 4u, 1, 0, &Layout));
    CHECK(Layout.RowPitch >= (1024u / 4u) * 8u);
    CHECK(Layout.StorageBytes <= PS4D3D9_MAX_RESOURCE_BYTES);

    CHECK(!Ps4D3d9PlanResource(
        PS4D3D9_MAX_TEXTURE_DIMENSION + 1u,
        16u, 1u, 4u, 1u, 0, 0, &Layout));
    CHECK(!Ps4D3d9PlanResource(
        4096u, 4096u, 4u, 4u, 4u, 0, 0, &Layout));
    CHECK(!Ps4D3d9PlanResource(16u, 16u, 1u, 0u, 1u, 0, 0, &Layout));
    CHECK(!Ps4D3d9PlanResource(0u, 16u, 1u, 4u, 1u, 0, 0, &Layout));
    CHECK(!Ps4D3d9PlanResource(
        16u, 16u, 1u, 4u,
        PS4D3D9_MAX_SUBRESOURCES + 1u, 0, 0, &Layout));
    {
        uint32_t DepthStencilBytes = 0;

        CHECK(Ps4D3d9DepthStencilBytes(
            512u, 128u, 1, &DepthStencilBytes));
        CHECK(DepthStencilBytes == 81920u);
        CHECK(Ps4D3d9DepthStencilBytes(
            512u, 128u, 0, &DepthStencilBytes));
        CHECK(DepthStencilBytes == 65536u);
        CHECK(!Ps4D3d9DepthStencilBytes(
            0u, 128u, 1, &DepthStencilBytes));
    }
    CHECK(Ps4D3d9RangeValid(0u, 3u, 16u, 64u));
    CHECK(Ps4D3d9RangeValid(32u, 2u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(33u, 2u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(0u, 5u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(0u, 1u, 0u, 64u));
    return 0;
}
