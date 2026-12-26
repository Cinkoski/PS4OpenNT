/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * screentext.c - read the stub's on-screen console back from a screendump
 * (host tool for test/screen.sh).
 *
 *   screentext SHOT.ppm X0 Y0 SCALE COLS ROWS
 *
 * The geometry is the one the stub logs ("screen: COLSxROWS text cells at
 * X0,Y0, font scale SCALE"). Each cell is 8x10 font pixels with the 8x8 glyph
 * in rows 1-8; its background is taken from the blank top row and every glyph
 * pixel that differs from it is a set bit. Output: one line per text row,
 * "rrggbb text" with the background color of the first cell and the text with
 * trailing blanks removed; a cell that matches no glyph prints as '~'.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ps4/hdmi/font8x8.h"

static unsigned char *img;
static long width, height;

static unsigned long px(long x, long y)
{
    const unsigned char *p;

    if (x < 0 || y < 0 || x >= width || y >= height)
        return ~0ul;
    p = img + (y * width + x) * 3;
    return (unsigned long)p[0] << 16 | p[1] << 8 | p[2];
}

static long next_num(FILE *f)
{
    int c;
    long v = 0;

    while ((c = getc(f)) != EOF && (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '#'))
        if (c == '#')
            while ((c = getc(f)) != EOF && c != '\n')
                ;
    if (c < '0' || c > '9')
        return -1;
    do
        v = v * 10 + (c - '0');
    while ((c = getc(f)) != EOF && c >= '0' && c <= '9');
    return v;
}

int main(int argc, char **argv)
{
    long x0, y0, s, cols, rows, maxval;
    FILE *f;

    if (argc != 7) {
        fprintf(stderr, "usage: %s SHOT.ppm X0 Y0 SCALE COLS ROWS\n", argv[0]);
        return 2;
    }
    x0 = atol(argv[2]);
    y0 = atol(argv[3]);
    s = atol(argv[4]);
    cols = atol(argv[5]);
    rows = atol(argv[6]);
    f = fopen(argv[1], "rb");
    if (!f || getc(f) != 'P' || getc(f) != '6') {
        fprintf(stderr, "%s: not a binary PPM\n", argv[1]);
        return 1;
    }
    width = next_num(f);
    height = next_num(f);
    maxval = next_num(f);
    if (width <= 0 || height <= 0 || maxval != 255 || s <= 0 || cols <= 0 || rows <= 0) {
        fprintf(stderr, "%s: unsupported PPM or geometry\n", argv[1]);
        return 1;
    }
    img = malloc((size_t)width * height * 3);
    if (!img || fread(img, 3, (size_t)width * height, f) != (size_t)width * height) {
        fprintf(stderr, "%s: truncated\n", argv[1]);
        return 1;
    }
    fclose(f);
    if (x0 + cols * 8 * s > width || y0 + rows * 10 * s > height) {
        fprintf(stderr, "text area %ldx%ld cells at %ld,%ld (scale %ld) exceeds the %ldx%ld image\n", cols, rows,
                x0, y0, s, width, height);
        return 1;
    }

    for (long r = 0; r < rows; r++) {
        char line[1024];
        long n = 0, len = 0;

        for (long c = 0; c < cols && c < (long)sizeof(line) - 1; c++) {
            long cx = x0 + c * 8 * s, cy = y0 + r * 10 * s;
            unsigned long bg = px(cx, cy);
            unsigned char g[8] = {0};
            int ch = '~';

            for (int gy = 0; gy < 8; gy++)
                for (int gx = 0; gx < 8; gx++)
                    if (px(cx + gx * s + s / 2, cy + (gy + 1) * s + s / 2) != bg)
                        g[gy] |= 1 << gx;
            for (int k = ' '; k < 0x7F; k++)
                if (!memcmp(g, font8x8_basic[k], 8)) {
                    ch = k;
                    break;
                }
            line[n++] = (char)ch;
            if (ch != ' ')
                len = n;
        }
        line[len] = 0;
        printf("%06lx %s\n", px(x0, y0 + r * 10 * s), line);
    }
    free(img);
    return 0;
}
