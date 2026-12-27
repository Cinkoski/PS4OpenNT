/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     P43D rasterized stream-output ABI contract
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRUE true
#define FALSE false
#define FIELD_OFFSET(type, member) offsetof(type, member)
typedef bool BOOL, BOOLEAN;
typedef int32_t LONG;
typedef uint32_t ULONG, UINT;
typedef uint64_t ULONGLONG;
typedef uint8_t UCHAR;

#include <ps4/ps4_wddm_3d.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    PS4_WDDM_3D_CMD cmd = {0};

    CHECK(sizeof(cmd) == 4376);
    cmd.Magic = PS4_WDDM_3D_CMD_MAGIC;
    cmd.Version = PS4_WDDM_3D_CMD_VERSION_GS_SO |
                  PS4_WDDM_3D_CMD_VERSION_EXTENDED_BINDINGS;
    cmd.Op = PS4_3D_OP_DRAW;
    cmd.Size = sizeof(cmd);
    cmd.Topology = PS4_3D_TOPO_TRILIST;
    cmd.VertexOrIndexCount = 3;
    cmd.InstanceCount = 1;
    cmd.Vs.CodeSizeBytes = 16;
    cmd.Vs.PgmRsrc2 = 0x1f20;
    cmd.Ps.CodeSizeBytes = 16;
    cmd.GsSo.RasterizedStream = 0;
    cmd.GsSo.Targets[0].Enabled = 1;
    cmd.GsSo.Targets[0].BufferBytes = 256;
    cmd.GsSo.Targets[0].StrideBytes = 16;
    cmd.GsSo.Streams[0] = 0;

    CHECK(PS4_WDDM_3D_CMD_VALID_VERSION(&cmd));
    CHECK(PS4_WDDM_3D_CMD_HAS_GS_SO(&cmd));
    CHECK(Ps4WddmValidSoDraw(&cmd));
    CHECK(Ps4WddmGsSoRasterizes(&cmd));
    cmd.DrawFlags = PS4_3D_DRAW_BLEND_ENABLE |
                    PS4_3D_DRAW_DEPTH_ENABLE |
                    PS4_3D_DRAW_SCISSOR_ENABLE;
    CHECK(Ps4WddmValidSoDraw(&cmd));

    cmd.Ps.CodeSizeBytes = 0;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.Ps.CodeSizeBytes = 16;
    cmd.GsSo.RasterizedStream = 1; /* It needs no buffer of its own. */
    CHECK(Ps4WddmValidSoDraw(&cmd));
    cmd.GsSo.RasterizedStream = 4;
    CHECK(!Ps4WddmValidSoDraw(&cmd));
    cmd.Ps.CodeSizeBytes = 0;
    cmd.GsSo.RasterizedStream = UINT32_MAX;
    cmd.DrawFlags = 0;
    CHECK(Ps4WddmValidSoDraw(&cmd));
    CHECK(!Ps4WddmGsSoRasterizes(&cmd));

    CHECK(Ps4WddmVbCount(&cmd) == PS4_3D_MAX_VBS);
    cmd.Version |= PS4_WDDM_3D_CMD_VERSION_EXTENDED_VBS;
    CHECK(Ps4WddmVbCount(&cmd) == PS4_3D_MAX_WDDM_VBS);
    Ps4WddmVbMutable(&cmd, 31)->ByteSize = 4096;
    Ps4WddmVbMutable(&cmd, 31)->Stride = 32;
    CHECK(Ps4WddmVb(&cmd, 31)->ByteSize == 4096 &&
          Ps4WddmVb(&cmd, 31)->Stride == 32);
    CHECK(PS4_3D_VB_PATCH_OFFSET(31) ==
          offsetof(PS4_WDDM_3D_CMD, ExtendedVbs) +
              27 * sizeof(PS4_3D_BUFFER_BINDING));
    {
        ULONGLONG span = 0;
        cmd.GsSo.RasterizedStream = 0;
        cmd.GsSo.Targets[0].Enabled = 1;
        cmd.GsSo.Targets[0].BufferBytes = 256;
        cmd.GsSo.Targets[0].StrideBytes = 16;
        cmd.Ps.CodeSizeBytes = 16;
        CHECK(Ps4WddmSoPatchSpan(
                  &cmd, PS4_3D_GS_SO_BUFFER_PATCH_OFFSET(0), 0, &span) &&
              span == 256);
    }

    return EXIT_SUCCESS;
}
