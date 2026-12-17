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
    CHECK(Ps4D3d9RangeValid(0u, 3u, 16u, 64u));
    CHECK(Ps4D3d9RangeValid(32u, 2u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(33u, 2u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(0u, 5u, 16u, 64u));
    CHECK(!Ps4D3d9RangeValid(0u, 1u, 0u, 64u));
    return 0;
}
