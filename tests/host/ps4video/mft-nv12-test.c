/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     See COPYING in the top-level directory
 * PURPOSE:     Validate coded NV12 staging for non-multiple MFT geometry
 */

#include "ps4mft_nv12.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        return EXIT_FAILURE; \
    } \
} while (0)

int
main(void)
{
    const ULONG VisibleWidth = 318, VisibleHeight = 178;
    const ULONG CodedWidth = 320, CodedHeight = 192;
    const ULONG SourcePitch = 322;
    const SIZE_T SourceBytes =
        (SIZE_T)SourcePitch * VisibleHeight +
        (SIZE_T)SourcePitch * VisibleHeight / 2;
    const SIZE_T DestinationBytes =
        (SIZE_T)CodedWidth * CodedHeight +
        (SIZE_T)CodedWidth * CodedHeight / 2;
    UCHAR *Source = malloc(SourceBytes);
    UCHAR *Destination = malloc(DestinationBytes);
    UCHAR *Rejected = malloc(DestinationBytes);
    const SIZE_T CodedUv = (SIZE_T)CodedWidth * CodedHeight;
    const SIZE_T SourceUv = (SIZE_T)SourcePitch * VisibleHeight;

    CHECK(Source != NULL && Destination != NULL && Rejected != NULL);
    for (SIZE_T Index = 0; Index < SourceBytes; ++Index)
        Source[Index] = (UCHAR)(Index % 251);
    memset(Destination, 0xA5, DestinationBytes);
    CHECK(Ps4MftStageNv12(
              Destination, DestinationBytes,
              CodedWidth, CodedHeight,
              Source, SourceBytes, SourcePitch,
              VisibleWidth, VisibleHeight));

    for (ULONG Row = 0; Row < VisibleHeight; ++Row)
    {
        const UCHAR *Input = Source + (SIZE_T)Row * SourcePitch;
        const UCHAR *Output = Destination + (SIZE_T)Row * CodedWidth;
        CHECK(memcmp(Output, Input, VisibleWidth) == 0);
        CHECK(Output[VisibleWidth] == Input[VisibleWidth - 1]);
        CHECK(Output[VisibleWidth + 1] == Input[VisibleWidth - 1]);
    }
    for (ULONG Row = VisibleHeight; Row < CodedHeight; ++Row)
        CHECK(memcmp(Destination + (SIZE_T)Row * CodedWidth,
                     Destination + (SIZE_T)(VisibleHeight - 1) * CodedWidth,
                     CodedWidth) == 0);

    for (ULONG Row = 0; Row < VisibleHeight / 2; ++Row)
    {
        const UCHAR *Input = Source + SourceUv + (SIZE_T)Row * SourcePitch;
        const UCHAR *Output = Destination + CodedUv + (SIZE_T)Row * CodedWidth;
        CHECK(memcmp(Output, Input, VisibleWidth) == 0);
        CHECK(Output[VisibleWidth] == Input[VisibleWidth - 2]);
        CHECK(Output[VisibleWidth + 1] == Input[VisibleWidth - 1]);
    }
    for (ULONG Row = VisibleHeight / 2; Row < CodedHeight / 2; ++Row)
        CHECK(memcmp(Destination + CodedUv + (SIZE_T)Row * CodedWidth,
                     Destination + CodedUv +
                         (SIZE_T)(VisibleHeight / 2 - 1) * CodedWidth,
                     CodedWidth) == 0);

    memset(Rejected, 0xCC, DestinationBytes);
    CHECK(!Ps4MftStageNv12(
              Rejected, DestinationBytes - 1,
              CodedWidth, CodedHeight,
              Source, SourceBytes, SourcePitch,
              VisibleWidth, VisibleHeight));
    for (SIZE_T Index = 0; Index < DestinationBytes; ++Index)
        CHECK(Rejected[Index] == 0xCC);
    CHECK(!Ps4MftStageNv12(
              Rejected, DestinationBytes,
              CodedWidth, CodedHeight,
              Source, SourceBytes - 1, SourcePitch,
              VisibleWidth, VisibleHeight));
    CHECK(!Ps4MftStageNv12(
              Rejected, DestinationBytes,
              CodedWidth, CodedHeight,
              Source, SourceBytes, SourcePitch,
              VisibleWidth - 1, VisibleHeight));

    free(Rejected);
    free(Destination);
    free(Source);
    return EXIT_SUCCESS;
}
