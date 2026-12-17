/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Validate Liverpool/Gladius VCE command construction
 */

#include "ps4_vce.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        return EXIT_FAILURE; \
    } \
} while (0)

static PS4_VCE_H264_WORKSPACE
Workspace(PS4_VCE_BOOT_BUFFERS *Owner, PS4_VCE_REVISION Revision)
{
    PS4_VCE_H264_WORKSPACE Result = {0};
    Result.Owner = Owner;
    Result.Handle = 7;
    Result.NativeHandle = 0x1234;
    Result.Config = (PS4_VCE_H264_CONFIG){
        .CodedWidth = 320, .CodedHeight = 192,
        .VisibleWidth = 320, .VisibleHeight = 180,
        .ProfileIdc = PS4_VCE_H264_PROFILE_MAIN, .LevelIdc = 31,
        .FrameRateNumerator = 30, .FrameRateDenominator = 1,
        .QpI = 20, .QpP = 24, .MaxBitstreamBytes = 1024 * 1024
    };
    Result.Layout.Pitch = Revision == Ps4VceRevisionGladius ? 320 : 320;
    Result.Layout.InputRows = 192;
    Result.Layout.InputBytes = 320 * 192 * 3 / 2;
    Result.Layout.MetadataOffset = 0x10000;
    Result.Layout.BitstreamOffset = 0x11000;
    Result.Layout.HeaderOffset = 0x700000;
    Result.Layout.FeedbackOffset = 0x780000;
    Result.Layout.DirectBitstreamOffset = 0x790000;
    Result.Layout.PoolBytes = PS4_VCE_GLADIUS_POOL_BYTES;
    Result.Layout.PrivateBytes = 0x800000;
    Result.Private = (PS4_GPU_ALLOC){
        .Size = Result.Layout.PrivateBytes,
        .GpuMcAddr = 0x10000000,
        .CpuVa = (PVOID)1, .CpuVaMapped = TRUE
    };
    Result.Input = (PS4_GPU_ALLOC){
        .Size = Result.Layout.InputBytes,
        .GpuMcAddr = 0x20000000,
        .CpuVa = (PVOID)1, .CpuVaMapped = TRUE
    };
    Result.Upload = (PS4_GPU_ALLOC){
        .Size = PS4_VCE_UPLOAD_BYTES,
        .GpuMcAddr = 0x30000000,
        .CpuVa = (PVOID)1, .CpuVaMapped = TRUE
    };
    return Result;
}

static BOOLEAN
ValidPackets(const PS4_VCE_COMMAND_IMAGE *Image)
{
    for (ULONG Offset = 8; Offset < Image->Dwords;)
    {
        const ULONG Length = Image->Words[Offset] / sizeof(ULONG);
        if (Length < 2 || Length > Image->Dwords - Offset)
            return FALSE;
        Offset += Length;
    }
    return TRUE;
}

int
main(void)
{
    PS4_VCE_BOOT_BUFFERS Owner = {.Revision = Ps4VceRevisionLiverpool};
    PS4_VCE_H264_WORKSPACE Liverpool = Workspace(&Owner, Ps4VceRevisionLiverpool);
    PS4_VCE_H264_WORKSPACE Gladius = Workspace(&Owner, Ps4VceRevisionGladius);
    PS4_VCE_COMMAND_IMAGE Image;
    PS4_VCE_H264_PICTURE Idr =
    {
        .FrameNumber = 0, .PictureOrderCount = 0,
        .PictureType = PS4_VCE_H264_PICTURE_IDR,
        .Flags = PS4_VCE_H264_FLAG_INSERT_HEADERS
    };
    PS4_VCE_H264_PICTURE P =
    {
        .FrameNumber = 7, .PictureOrderCount = 14,
        .PictureType = PS4_VCE_H264_PICTURE_P
    };

    CHECK(Ps4VceSessionAfterSubmissionFailure(
              Ps4VceSessionOpen, Ps4VceDmaArmed) == Ps4VceSessionOpen);
    CHECK(Ps4VceSessionAfterSubmissionFailure(
              Ps4VceSessionOpen, Ps4VceDmaDrainRequired) == Ps4VceSessionUnproven);
    CHECK(Ps4VceSessionAfterSubmissionFailure(
              Ps4VceSessionClosed, Ps4VceDmaDrainRequired) == Ps4VceSessionUnproven);
    CHECK(Ps4VceWorkspaceMayRelease(Ps4VceSessionClosed, Ps4VceDmaArmed));
    CHECK(!Ps4VceWorkspaceMayRelease(Ps4VceSessionOpen, Ps4VceDmaArmed));
    CHECK(!Ps4VceWorkspaceMayRelease(Ps4VceSessionOpen, Ps4VceDmaDrainRequired));
    CHECK(Ps4VceWorkspaceMayRelease(Ps4VceSessionOpen, Ps4VceDmaStopped));
    CHECK(Ps4VceWorkspaceMayRelease(Ps4VceSessionUnproven, Ps4VceDmaStopped));
    CHECK(!Ps4VceValidH264Config(&(PS4_VCE_H264_CONFIG){
        .CodedWidth = 320, .CodedHeight = 192,
        .VisibleWidth = 320, .VisibleHeight = 180,
        .ProfileIdc = PS4_VCE_H264_PROFILE_HIGH, .LevelIdc = 31,
        .FrameRateNumerator = 30, .FrameRateDenominator = 1,
        .MaxBitstreamBytes = 1024
    }));
    CHECK(!Ps4VceValidH264Config(&(PS4_VCE_H264_CONFIG){
        .CodedWidth = 336, .CodedHeight = 192,
        .VisibleWidth = 318, .VisibleHeight = 180,
        .ProfileIdc = PS4_VCE_H264_PROFILE_MAIN, .LevelIdc = 31,
        .FrameRateNumerator = 30, .FrameRateDenominator = 1,
        .MaxBitstreamBytes = 1024
    }));

    CHECK(Ps4VceBuildLiverpoolCreate(&Liverpool, Liverpool.NativeHandle, &Image) == STATUS_SUCCESS);
    CHECK(Image.Dwords == 57 && Image.Words[2] == Liverpool.NativeHandle);
    CHECK(Image.Words[11] == 320 && Image.Words[17] == 0 && Image.Words[18] != 0);
    CHECK(Ps4VceBuildLiverpoolEncode(&Liverpool, &Idr, Liverpool.Input.GpuMcAddr, &Image) ==
          STATUS_SUCCESS);
    CHECK(Image.Dwords > 300 && Image.Words[2] == Liverpool.NativeHandle);
    CHECK(Image.Words[295] == PS4_VCE_H264_PICTURE_IDR &&
          Image.Words[299] == 0 && Image.Words[301] == 0);
    Liverpool.Config.ProfileIdc = PS4_VCE_H264_PROFILE_HIGH;
    CHECK(Ps4VceBuildLiverpoolCreate(&Liverpool, Liverpool.NativeHandle, &Image) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Image.Dwords == 0);
    Liverpool.Config.ProfileIdc = PS4_VCE_H264_PROFILE_MAIN;

    CHECK(Ps4VceBuildGladiusCreate(&Gladius, Gladius.NativeHandle, &Image) == STATUS_SUCCESS);
    CHECK(Image.Dwords == 43 && Image.Words[2] == Gladius.NativeHandle);
    Gladius.Config.ProfileIdc = PS4_VCE_H264_PROFILE_HIGH;
    CHECK(Ps4VceBuildGladiusCreate(&Gladius, Gladius.NativeHandle, &Image) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Image.Dwords == 0);
    Gladius.Config.ProfileIdc = PS4_VCE_H264_PROFILE_MAIN;
    CHECK(Ps4VceBuildGladiusEncode(&Gladius, &Idr, Gladius.Input.GpuMcAddr, TRUE, FALSE, &Image) ==
          STATUS_SUCCESS);
    CHECK(Image.Words[2] == Gladius.NativeHandle && ValidPackets(&Image));
    CHECK(Ps4VceBuildGladiusEncode(&Gladius, &P, Gladius.Input.GpuMcAddr, FALSE, FALSE, &Image) ==
          STATUS_SUCCESS);
    CHECK(Image.Words[2] == Gladius.NativeHandle && ValidPackets(&Image));
    CHECK(Ps4VceBuildGladiusEncode(&Gladius, &P, Gladius.Input.GpuMcAddr, FALSE, TRUE, &Image) ==
          STATUS_NOT_SUPPORTED);
    CHECK(Ps4VceBuildLiverpoolEncode(&Liverpool, &P, 0, &Image) == STATUS_INVALID_PARAMETER);
    return EXIT_SUCCESS;
}
