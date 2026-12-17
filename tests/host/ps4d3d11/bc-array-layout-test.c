/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     PS4 native BC array and cube layout validation
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int32_t LONG;
typedef int BOOLEAN;
typedef uint32_t D3DDDIFORMAT;
typedef size_t SIZE_T;
typedef struct { LONG left, top, right, bottom; } RECT;

#define FALSE 0
#define TRUE 1
#define FIELD_OFFSET(type, member) offsetof(type, member)

#include <ps4/ps4gfx7_bc.h>
#include <libernt/drivers/directx/ps4_wddm_3d.h>
#include <libernt/drivers/directx/softgpu_2d_shared.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    ULONG pitch, slice;
    ULONGLONG total;
    ULONG esgs, gsvs, point_total;
    ULONGLONG end;
    PS4_WDDM_3D_CMD cmd = {0};
    SOFTGPU_LINEAR_ALIGNED_ALLOCATION_DATA aligned = {
        PS4_GFX7_TESS_TRI_RING_BYTES,
        SOFTGPU_LINEAR_ALIGNED_MAGIC,
        1UL << 19
    };

    CHECK(Ps4Gfx7BcArrayLayout(4, 4, 8, 1, &pitch, &slice, &total));
    CHECK(pitch == 64 && slice == 512 && total == 512);

    CHECK(Ps4Gfx7BcArrayLayout(16, 16, 16, 6, &pitch, &slice, &total));
    CHECK(pitch == 128 && slice == 1024 && total == 6144);

    CHECK(!Ps4Gfx7BcArrayLayout(0, 16, 16, 6, &pitch, &slice, &total));
    CHECK(!Ps4Gfx7BcArrayLayout(16, 16, 4, 6, &pitch, &slice, &total));
    CHECK(!Ps4Gfx7BcArrayLayout(16, 16, 16, 0, &pitch, &slice, &total));
    CHECK(!Ps4Gfx7BcArrayLayout(16, 16, 16, 2049, &pitch, &slice, &total));

    CHECK(Ps4WddmFormatIsSrgb(PS4_3D_FMT_B4G4R4A4_SRGB));
    CHECK(Ps4WddmFormatIsSrgb(PS4_3D_FMT_BC3_SRGB));
    CHECK(!Ps4WddmFormatIsSrgb(PS4_3D_FMT_B4G4R4A4_UNORM));
    CHECK(!Ps4WddmFormatIsSrgb(PS4_3D_FMT_BC3_UNORM));
    CHECK(Ps4Gfx7ArraySpan(0, 256UL << 20, 16, 1, &end));
    CHECK(end == (1ULL << 32));
    CHECK(Ps4Gfx7ArraySpan(0, 256UL << 20, 15, 1, &end));
    CHECK(end == 0xf0000000ULL);
    CHECK(!Ps4Gfx7ArraySpan(0, 0, 6, 1, &end));

    CHECK(Ps4WddmPointGsRingSizes(5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(esgs == 163840 && gsvs == 2621440 && point_total == 2785280);
    CHECK(!Ps4WddmPointGsRingSizes(0, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(!Ps4WddmPointGsRingSizes(5, 5, 17, &esgs, &gsvs, &point_total));
    CHECK(Ps4WddmGeometryGsRingSizes(2, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(esgs == 327680 && gsvs == 2621440 && point_total == 2949120);
    CHECK(Ps4WddmGeometryGsRingSizes(3, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(esgs == 491520 && gsvs == 2621440 && point_total == 3112960);
    CHECK(Ps4WddmGeometryGsRingSizes(4, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(esgs == 655360 && gsvs == 2621440 && point_total == 3276800);
    CHECK(Ps4WddmGeometryGsRingSizes(6, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(esgs == 983040 && gsvs == 2621440 && point_total == 3604480);
    CHECK(!Ps4WddmGeometryGsRingSizes(0, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(!Ps4WddmGeometryGsRingSizes(5, 5, 5, 16, &esgs, &gsvs, &point_total));
    CHECK(Ps4WddmGeometryGsTopologyValid(1, PS4_3D_TOPO_POINTLIST));
    CHECK(Ps4WddmGeometryGsTopologyValid(2, PS4_3D_TOPO_LINELIST));
    CHECK(Ps4WddmGeometryGsTopologyValid(2, PS4_3D_TOPO_LINESTRIP));
    CHECK(Ps4WddmGeometryGsTopologyValid(3, PS4_3D_TOPO_TRILIST));
    CHECK(Ps4WddmGeometryGsTopologyValid(3, PS4_3D_TOPO_TRISTRIP));
    CHECK(Ps4WddmGeometryGsTopologyValid(4, PS4_3D_TOPO_LINELIST_ADJ));
    CHECK(Ps4WddmGeometryGsTopologyValid(4, PS4_3D_TOPO_LINESTRIP_ADJ));
    CHECK(Ps4WddmGeometryGsTopologyValid(6, PS4_3D_TOPO_TRILIST_ADJ));
    CHECK(Ps4WddmGeometryGsTopologyValid(6, PS4_3D_TOPO_TRISTRIP_ADJ));
    CHECK(!Ps4WddmGeometryGsTopologyValid(2, PS4_3D_TOPO_LINELIST_ADJ));
    CHECK(!Ps4WddmGeometryGsTopologyValid(3, PS4_3D_TOPO_TRISTRIP_ADJ));
    CHECK(Ps4WddmGeometryGsVersion(1) == PS4_WDDM_3D_CMD_VERSION_POINT_GS);
    CHECK(Ps4WddmGeometryGsVersion(2) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS);
    CHECK(Ps4WddmGeometryGsVersion(3) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS);
    CHECK(Ps4WddmGeometryGsVersion(4) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS);
    CHECK(Ps4WddmGeometryGsVersion(6) == PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS);
    CHECK(!Ps4WddmGeometryGsVersion(0));
    CHECK(!Ps4WddmGeometryGsVersion(5));
    CHECK(Ps4WddmVsDistanceMasksForTopology(0x0205, PS4_3D_TOPO_TRILIST) == 0x0205);
    CHECK(Ps4WddmVsDistanceMasksForTopology(0x0005, PS4_3D_TOPO_POINTLIST) == 0x0500);
    CHECK(Ps4WddmVsDistanceMasksForTopology(0x0205, PS4_3D_TOPO_POINTLIST) == 0x0700);
    cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_POINT_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Size = sizeof(cmd);
    CHECK(sizeof(cmd) == 4376);
    CHECK(PS4_WDDM_3D_CMD_HAS_POINT_GS(&cmd));
    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    cmd.PointGs.Instances = 32;
    CHECK(Ps4WddmPointGsInstances(&cmd) == 32);
    cmd.PointGs.Instances = 33;
    CHECK(Ps4WddmPointGsInstances(&cmd) == 33);
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_POINT_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, FALSE, FALSE));
    CHECK(Ps4WddmGeometryGsQualified(&cmd, TRUE, FALSE));
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GEOMETRY_GS |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    CHECK(!Ps4WddmGeometryGsQualified(&cmd, TRUE, FALSE));
    CHECK(Ps4WddmGeometryGsQualified(&cmd, TRUE, TRUE));
    CHECK(SoftGpuLinearAlignedDataValid(&aligned));
    aligned.Alignment = 3UL << 17;
    CHECK(!SoftGpuLinearAlignedDataValid(&aligned));
    aligned.Alignment = 1UL << 19;
    aligned.Magic = 0;
    CHECK(!SoftGpuLinearAlignedDataValid(&aligned));

    return EXIT_SUCCESS;
}
