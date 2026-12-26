/* SPDX-License-Identifier: GPL-3.0-or-later */
// UNIT-MODULES: gop.c
/* test_gop.c - essential Blt checks (gop.c): bounds, overflow, overlapping copies. */
#include "shim.h"

#define W     40
#define H     30
#define PITCH 48                    /* scan-line padding must never be written */

static UINT32 fb[H][PITCH];

static EFI_STATUS blt(void *buf, EFI_GRAPHICS_OUTPUT_BLT_OPERATION op, UINTN sx, UINTN sy, UINTN dx, UINTN dy,
                      UINTN w, UINTN h)
{
    return g_gop.Blt(&g_gop, buf, op, sx, sy, dx, dy, w, h, 0);
}

static void pattern(void)
{
    for (UINT32 y = 0; y < H; y++)
        for (UINT32 x = 0; x < PITCH; x++)
            fb[y][x] = y << 16 | x;
}

int main(void)
{
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL px = { 1, 2, 3, 4 };
    const UINTN M = ~(UINTN)0;
    static UINT32 ref[H][PITCH];

    unit_setup_bs();
    gop_setup((UINTN)fb, W, H, PITCH);
    CHECK_EQ(g_gop.Mode->FrameBufferSize, sizeof(fb));

    /* out of bounds (incl. x + w wrap-around), empty, NULL buffer: rejected, nothing written */
    pattern();
    memcpy(ref, fb, sizeof(fb));
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, W - 1, 0, 2, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, 0, H, 1, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, M, 0, 2, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, 1, 1, 1, M), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, 0, 0, 0, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(NULL, EfiBltBufferToVideo, 0, 0, 0, 0, 1, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiBltVideoToBltBuffer, W - 1, H - 1, 0, 0, 1, 2), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(NULL, EfiBltVideoToVideo, 0, 0, 1, 0, W, 1), EFI_INVALID_PARAMETER);
    CHECK_ST(blt(&px, EfiGraphicsOutputBltOperationMax, 0, 0, 0, 0, 1, 1), EFI_INVALID_PARAMETER);
    CHECK(!memcmp(ref, fb, sizeof(fb)));

    /* fill up to the last pixel, padding untouched */
    CHECK_ST(blt(&px, EfiBltVideoFill, 0, 0, W - 2, H - 2, 2, 2), EFI_SUCCESS);
    CHECK_EQ(fb[H - 1][W - 1], 0x04030201);
    CHECK_EQ(fb[H - 1][W], ref[H - 1][W]);
    CHECK_EQ(fb[H - 3][W - 1], ref[H - 3][W - 1]);

    /* overlapping VideoToVideo in both directions */
    for (int dir = 0; dir < 2; dir++) {
        UINTN s = dir ? 3 : 0, d = dir ? 0 : 3;
        pattern();
        memcpy(ref, fb, sizeof(fb));
        for (UINTN y = 0; y < 20; y++)
            for (UINTN x = 0; x < 20; x++)
                ref[d + y][d + x] = (UINT32)((s + y) << 16 | (s + x));
        CHECK_ST(blt(NULL, EfiBltVideoToVideo, s, s, d, d, 20, 20), EFI_SUCCESS);
        CHECK(!memcmp(ref, fb, sizeof(fb)));
    }

    /* BufferToVideo / VideoToBltBuffer round trip with Delta = Width * 4 */
    UINT32 buf[2][3] = { { 1, 2, 3 }, { 4, 5, 6 } }, back[2][3] = { { 0 } };
    CHECK_ST(blt(buf, EfiBltBufferToVideo, 0, 0, W - 3, H - 2, 3, 2), EFI_SUCCESS);
    CHECK_ST(blt(back, EfiBltVideoToBltBuffer, W - 3, H - 2, 0, 0, 3, 2), EFI_SUCCESS);
    CHECK(!memcmp(buf, back, sizeof(buf)) && fb[H - 1][W - 1] == 6);
    return unit_report();
}
