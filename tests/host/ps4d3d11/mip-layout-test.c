/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later
 * PURPOSE:     GFX7 mip layouts for every color format size, BC and dimension
 */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int BOOLEAN;

#define FALSE 0
#define TRUE 1
#define MAXULONG 0xffffffffUL

#include <ps4/ps4gfx7_mip.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* Expected values come from the AddrLib rules by hand: offset, pitch, rows, slice. */
typedef struct
{
    PS4_GFX7_MIP_DESC Desc;
    PS4_GFX7_MIP_LEVEL Levels[5];
    ULONG Span;
} CASE;

static const CASE Cases[] = {
    /* 16x16 RGBA8, 6 slices padded to 8. */
    {{16, 16, 1, 6, 5, 4, FALSE},
     {{0, 64, 16, 1024}, {0x2000, 64, 8, 512}, {0x3000, 64, 4, 256}, {0x3800, 128, 2, 256}, {0x4000, 256, 1, 256}},
     0x4800},
    /* The same size with one byte per texel: 64-texel rows, 256-texel slices. */
    {{16, 16, 1, 1, 5, 1, FALSE},
     {{0, 64, 16, 1024}, {0x400, 64, 8, 512}, {0x600, 64, 4, 256}, {0x700, 128, 2, 256}, {0x800, 256, 1, 256}},
     0x900},
    /* 16 bytes per texel: 8-texel rows, 64-texel slices. */
    {{16, 16, 1, 1, 5, 16, FALSE},
     {{0, 256, 16, 4096}, {0x1000, 128, 8, 1024}, {0x1400, 256, 4, 1024}, {0x1800, 512, 2, 1024},
      {0x1c00, 1024, 1, 1024}},
     0x2000},
    /* A volume halves its padded slice count. */
    {{16, 16, 8, 1, 5, 4, FALSE},
     {{0, 64, 16, 1024}, {0x2000, 64, 8, 512}, {0x2800, 64, 4, 256}, {0x2a00, 128, 2, 256}, {0x2b00, 256, 1, 256}},
     0x2c00},
    /* 100x50x5: pitch 128, rows 64, 8 slices; then 64, 32, 2; then 32, 16, 1. */
    {{100, 50, 5, 1, 3, 4, FALSE},
     {{0, 512, 64, 0x8000}, {0x40000, 256, 32, 0x2000}, {0x44000, 128, 16, 0x800}},
     0x44800},
    /* BC1 16x16 is 4x4 blocks in one 8x8 microtile, and so is every smaller level. */
    {{16, 16, 1, 12, 5, 8, TRUE},
     {{0, 64, 8, 512}, {0x2000, 64, 8, 512}, {0x4000, 64, 8, 512}, {0x6000, 64, 8, 512}, {0x8000, 64, 8, 512}},
     0xa000},
    /* BC7 100x60: 25x15 blocks pad to 32x16, then 16x8 and 8x8. */
    {{100, 60, 1, 1, 3, 16, TRUE},
     {{0, 512, 16, 8192}, {0x2000, 256, 8, 2048}, {0x2800, 128, 8, 1024}},
     0x2c00},
    {{16, 16, 8, 1, 1, 16, TRUE}, {{0, 128, 8, 1024}}, 0x2000},
    /* A row texture: every level is a single row of at least 256 bytes. */
    {{64, 1, 1, 1, 3, 2, FALSE}, {{0, 256, 1, 256}, {0x100, 256, 1, 256}, {0x200, 256, 1, 256}}, 0x300},
    /* 12 bytes per texel: 60 elements pad to 64, and the last level holds one texel of 64. */
    {{20, 16, 1, 2, 5, 12, FALSE},
     {{0, 256, 16, 4096}, {0x2000, 128, 8, 1024}, {0x2800, 64, 4, 256}, {0x2a00, 128, 2, 256}, {0x2c00, 256, 1, 256}},
     0x2e00},
};

/* The older layout for 32-bit 2D color has run on hardware; both must agree. */
static void
TestAgainstMip2d(void)
{
    static const ULONG Sizes[] = {1, 2, 3, 5, 16, 17, 100, 129, 512, 1000, 4097, 8192};
    PS4_GFX7_MIP2D_LEVEL Old[PS4_GFX7_MIP2D_MAX_LEVELS];
    PS4_GFX7_MIP_LEVEL New[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_GFX7_MIP_DESC Desc = {0, 0, 1, 1, 0, 4, FALSE};
    ULONG w, h, i, OldSpan, NewSpan;

    for (w = 0; w < COUNT(Sizes); ++w)
        for (h = 0; h < COUNT(Sizes); ++h)
            for (Desc.Levels = 2; Desc.Levels <= PS4_GFX7_MIP2D_MAX_LEVELS; ++Desc.Levels)
            {
                Desc.Width = Sizes[w];
                Desc.Height = Sizes[h];
                if (!Ps4Gfx7Mip2dLayout(Desc.Width, Desc.Height, Desc.Levels, Old, &OldSpan))
                {
                    CHECK(!Ps4Gfx7MipLayout(&Desc, New, &NewSpan));
                    continue;
                }
                CHECK(Ps4Gfx7MipLayout(&Desc, New, &NewSpan) && NewSpan == OldSpan);
                for (i = 0; i < Desc.Levels; ++i)
                    CHECK(New[i].Offset == Old[i].Offset && New[i].PitchBytes == Old[i].PitchBytes);
            }
}

int
main(void)
{
    PS4_GFX7_MIP_LEVEL Levels[PS4_GFX7_MIP_MAX_LEVELS];
    PS4_GFX7_MIP_DESC Desc;
    ULONG c, i, Span;

    for (c = 0; c < COUNT(Cases); ++c)
    {
        CHECK(Ps4Gfx7MipLayout(&Cases[c].Desc, Levels, &Span));
        for (i = 0; i < Cases[c].Desc.Levels; ++i)
        {
            const PS4_GFX7_MIP_LEVEL *Want = &Cases[c].Levels[i];

            if (Levels[i].Offset != Want->Offset || Levels[i].PitchBytes != Want->PitchBytes ||
                Levels[i].Rows != Want->Rows || Levels[i].SliceBytes != Want->SliceBytes)
            {
                fprintf(stderr, "case %u level %u: %x %u %u %u\n", c, i, Levels[i].Offset,
                        Levels[i].PitchBytes, Levels[i].Rows, Levels[i].SliceBytes);
                return EXIT_FAILURE;
            }
        }
        CHECK(Span == Cases[c].Span);
        CHECK(Ps4Gfx7MipLayout(&Cases[c].Desc, NULL, &Span) && Span == Cases[c].Span);
    }
    TestAgainstMip2d();

    /* 16384 texels have 15 levels. */
    Desc = (PS4_GFX7_MIP_DESC){16384, 16384, 1, 1, 15, 4, FALSE};
    CHECK(Ps4Gfx7MipLayout(&Desc, Levels, &Span) && Levels[1].Offset == 0x40000000 && Levels[14].PitchBytes == 256);
    Desc.Levels = 16;
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    Desc.Levels = 15;
    Desc.ElementBytes = 16; /* 5.3 GB */
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    Desc.ElementBytes = 6;
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    Desc = (PS4_GFX7_MIP_DESC){16, 16, 4, 2, 2, 4, FALSE};
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    Desc = (PS4_GFX7_MIP_DESC){16, 16, 1, 1, 6, 4, FALSE};
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    Desc = (PS4_GFX7_MIP_DESC){16, 16, 1, 1, 1, 4, TRUE};
    CHECK(!Ps4Gfx7MipLayout(&Desc, Levels, &Span));
    return EXIT_SUCCESS;
}
