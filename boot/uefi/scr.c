/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * scr.c - on-screen console for machines without a serial cable.
 *
 * Mirrors every byte sent to the UART (stub log, debug trace and the ConOut
 * text of the EFI applications) on the GOP framebuffer, from gop_probe() until
 * ExitBootServices(). Output from before the display is known is kept in a
 * ring buffer and replayed. A fault paints the exception report white on red,
 * even after ExitBootServices(), and the machine then halts.
 *
 * The terminal understands what kprintf and console.c send: \r \n \b \t, UTF-8
 * (shown as ASCII look-alikes) and the CSI sequences m (colors), H/f (cursor),
 * J and K. Glyphs are font8x8 scaled by an integer factor (2 at 1080p, 4 at
 * 2160p) in 8x10 cells, inside a margin for TV overscan. The framebuffer is
 * only written, never read (on the PS4 it is uncached or write-through): the
 * text grid and what is currently shown are both kept here, so a scroll only
 * repaints the cells that change. Scrolling jumps by a quarter of the screen.
 */
#include "stub.h"
#include "ps4/hdmi/font8x8.h"

#define MAXC 240
#define MAXR 135
#define BLANK(a) ((UINT16)(' ' | (a) << 8))
#define UNKNOWN 0xFFFF

enum { SCR_BUFFER, SCR_ON, SCR_OFF, SCR_STOPPED };

UINT32 g_scr_scale;                 /* cmdline fontscale=N, 0 = from the resolution */
int g_scr_disabled;                 /* cmdline noscreen */

static int state;                   /* SCR_BUFFER until scr_init() */
static UINT8 ring[32768];
static UINTN ring_n;

static volatile UINT32 *fb;
static UINT32 pitch, sc, x0, y0, cols, rows;
static UINT32 cx, cy;               /* cx == cols: wrap before the next glyph */
static UINT8 attr = 0x07;           /* EFI attribute: foreground | background << 4 */
static UINT16 text[MAXR][MAXC], shown[MAXR][MAXC];

static int esc;                     /* 0, 1 after ESC, 2 inside CSI */
static UINT32 par[8], npar;
static int priv;
static UINT32 ucp, uneed;           /* UTF-8 decoder */

/* EFI color order (bit 0 blue, 1 green, 2 red, 3 bright), as 0x00RRGGBB = BGRX in memory. */
static const UINT32 pal[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

static void draw_cell(UINT32 r, UINT32 c, UINT16 v)
{
    const UINT8 *g = font8x8_basic[v & 0x7F];
    UINT32 fg = pal[(v >> 8) & 15], bg = pal[(v >> 12) & 7];
    volatile UINT32 *p = fb + (UINTN)(y0 + r * 10 * sc) * pitch + x0 + c * 8 * sc;

    for (UINT32 y = 0; y < 10 * sc; y++, p += pitch) {
        UINT32 bits = y >= sc && y < 9 * sc ? g[y / sc - 1] : 0, x = 0;
        for (UINT32 gx = 0; gx < 8; gx++) {
            UINT32 color = (bits >> gx) & 1 ? fg : bg;
            for (UINT32 k = 0; k < sc; k++)
                p[x++] = color;
        }
    }
}

static void set_cell(UINT32 r, UINT32 c, UINT16 v)
{
    text[r][c] = v;
    if (shown[r][c] != v) {
        draw_cell(r, c, v);
        shown[r][c] = v;
    }
}

static void sync(void)
{
    for (UINT32 r = 0; r < rows; r++)
        for (UINT32 c = 0; c < cols; c++)
            if (shown[r][c] != text[r][c]) {
                draw_cell(r, c, text[r][c]);
                shown[r][c] = text[r][c];
            }
}

static void blank_cells(UINT32 r, UINT32 c0, UINT32 c1)
{
    for (UINT32 c = c0; c < c1; c++)
        text[r][c] = BLANK(attr);
}

static void scroll(UINT32 n)
{
    n = MIN(n, rows);
    for (UINT32 r = 0; r + n < rows; r++)
        memcpy(text[r], text[r + n], cols * sizeof(text[0][0]));
    for (UINT32 r = rows - n; r < rows; r++)
        blank_cells(r, 0, cols);
    cy = cy >= n ? cy - n : 0;
    sync();
}

static void line_feed(void)
{
    if (cy + 1 >= rows)
        scroll(MAX(rows / 4, 1));
    cy++;
}

static void put_glyph(UINT8 ch)
{
    if (cx >= cols) {
        cx = 0;
        line_feed();
    }
    set_cell(cy, cx++, (UINT16)(ch | attr << 8));
}

/* Code point -> a printable ASCII look-alike. */
static UINT8 ascii_of(UINT32 u)
{
    if (u >= 0x20 && u < 0x7F)
        return (UINT8)u;
    if (u == 0xA0)
        return ' ';
    if ((u >= 0x2500 && u <= 0x2501) || u == 0x2504 || u == 0x2505 || u == 0x2508 || u == 0x2509 ||
        u == 0x254C || u == 0x254D || u == 0x2550)
        return '-';
    if ((u >= 0x2502 && u <= 0x2503) || u == 0x2506 || u == 0x2507 || u == 0x250A || u == 0x250B ||
        u == 0x254E || u == 0x254F || u == 0x2551)
        return '|';
    if (u >= 0x2500 && u <= 0x257F)
        return '+';
    if (u >= 0x2580 && u <= 0x259F)
        return '#';
    switch (u) {
    case 0x2190: return '<';
    case 0x2191: return '^';
    case 0x2192: return '>';
    case 0x2193: return 'v';
    case 0x2022: case 0x25CF: return '*';
    case 0x2013: case 0x2014: return '-';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: return '"';
    default: return '?';
    }
}

static void csi(UINT8 f)
{
    static const UINT8 efi_of_ansi[8] = {0, 4, 2, 6, 1, 5, 3, 7};
    UINT32 p0 = npar ? par[0] : 0;

    if (priv)
        return;                     /* ESC[?25h/l (cursor), ...: no cursor is drawn */
    switch (f) {
    case 'm':
        for (UINT32 i = 0; i < MAX(npar, 1); i++) {
            UINT32 v = i < npar ? par[i] : 0;
            if (v == 0)
                attr = 0x07;
            else if (v == 1)
                attr |= 0x08;
            else if (v == 22)
                attr &= ~0x08;
            else if (v >= 30 && v <= 37)
                attr = (UINT8)((attr & 0x78) | efi_of_ansi[v - 30]);
            else if (v == 39)
                attr = (UINT8)((attr & 0x78) | 7);
            else if (v >= 90 && v <= 97)
                attr = (UINT8)((attr & 0x70) | 8 | efi_of_ansi[v - 90]);
            else if ((v >= 40 && v <= 47) || (v >= 100 && v <= 107))
                attr = (UINT8)((attr & 0x0F) | efi_of_ansi[v % 10] << 4);
            else if (v == 49)
                attr &= 0x0F;
        }
        break;
    case 'H':
    case 'f':
        cy = MIN(MAX(p0, 1), rows) - 1;
        cx = MIN(MAX(npar > 1 ? par[1] : 1, 1), cols) - 1;
        break;
    case 'J':
        if (p0 == 0 || p0 == 2) {
            UINT32 r0 = p0 == 2 ? 0 : cy + 1;
            if (p0 == 0)
                blank_cells(cy, MIN(cx, cols), cols);
            for (UINT32 r = r0; r < rows; r++)
                blank_cells(r, 0, cols);
            sync();
        }
        break;
    case 'K':
        blank_cells(cy, p0 == 0 ? MIN(cx, cols) : 0, p0 == 1 ? MIN(cx + 1, cols) : cols);
        sync();
        break;
    }
}

static void term_putc(UINT8 c)
{
    if (esc == 1) {
        esc = c == '[' ? 2 : 0;
        npar = 0;
        priv = 0;
        par[0] = 0;
        return;
    }
    if (esc == 2) {
        if (c >= '0' && c <= '9') {
            if (!npar)
                npar = 1;
            par[npar - 1] = MIN(par[npar - 1] * 10 + (c - '0'), 9999);
        } else if (c == ';') {
            if (!npar)
                npar = 1;
            if (npar < ARRAY_SIZE(par))
                par[npar++] = 0;
        } else if (c == '?' || c == '>' || c == '=') {
            priv = 1;
        } else if (c >= 0x40 && c <= 0x7E) {
            esc = 0;
            csi(c);
        } else if (c < 0x20 || c > 0x7E) {
            esc = 0;                /* broken sequence */
        }
        return;
    }
    if (uneed) {
        if ((c & 0xC0) == 0x80) {
            ucp = ucp << 6 | (c & 0x3F);
            if (--uneed == 0)
                put_glyph(ascii_of(ucp));
            return;
        }
        uneed = 0;
        put_glyph('?');
    }
    if (c >= 0xC0 && c < 0xF8) {
        uneed = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
        ucp = c & (0x3F >> uneed);
        return;
    }
    switch (c) {
    case 0x1B:
        esc = 1;
        return;
    case '\r':
        cx = 0;
        return;
    case '\n':
        line_feed();
        return;
    case '\b':
        if (cx > 0)
            cx--;
        return;
    case '\t':
        while (cx < cols - 1 && (++cx & 7))
            ;
        return;
    }
    if (c >= 0x20 && c < 0x7F)
        put_glyph(c);
    else if (c >= 0x80)
        put_glyph('?');
}

void scr_putc(UINT8 c)
{
    if (state == SCR_ON)
        term_putc(c);
    else if (state == SCR_BUFFER)
        ring[ring_n++ % sizeof(ring)] = c;
}

void scr_init(void)
{
    const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *mi;
    UINT32 w, h, mx, my;

    if (state != SCR_BUFFER)
        return;
    state = SCR_OFF;
    if (!g_gop.Mode)
        return;
    if (g_scr_disabled) {
        kputs("screen: no on-screen console (noscreen)\n");
        return;
    }
    mi = g_gop.Mode->Info;
    w = mi->HorizontalResolution;
    h = mi->VerticalResolution;
    sc = g_scr_scale ? g_scr_scale : MAX(h / 540, 1);
    mx = w / 24;
    my = h / 24;
    while (sc > 1 && ((w - 2 * mx) / (8 * sc) < 80 || (h - 2 * my) / (10 * sc) < 25))
        sc--;
    cols = MIN((w - 2 * mx) / (8 * sc), MAXC);
    rows = MIN((h - 2 * my) / (10 * sc), MAXR);
    if (cols < 40 || rows < 12) {
        kprintf("screen: %ux%u is too small for the on-screen console\n", w, h);
        return;
    }
    x0 = ((w - cols * 8 * sc) / 2) & ~1u;
    y0 = (h - rows * 10 * sc) / 2;
    pitch = mi->PixelsPerScanLine;
    fb = (volatile UINT32 *)(UINTN)g_gop.Mode->FrameBufferBase;
    for (UINT32 r = 0; r < MAXR; r++)
        for (UINT32 c = 0; c < MAXC; c++)
            text[r][c] = shown[r][c] = BLANK(0x07);   /* the backends cleared the framebuffer to black */
    cx = cy = 0;
    attr = 0x07;
    state = SCR_ON;
    if (ring_n > sizeof(ring))      /* screen only: the UART has it all */
        for (const char *s = "[... earlier output lost ...]\r\n"; *s; s++)
            term_putc((UINT8)*s);
    for (UINTN i = ring_n > sizeof(ring) ? ring_n - sizeof(ring) : 0; i < ring_n; i++)
        term_putc(ring[i % sizeof(ring)]);
    kprintf("screen: %ux%u text cells at %u,%u, font scale %u\n", cols, rows, x0, y0, sc);
}

void scr_stop(void)
{
    state = state == SCR_ON ? SCR_STOPPED : SCR_OFF;
}

void scr_off(void)
{
    state = SCR_OFF;
}

/* The framebuffer was overwritten (GOP SetMode): repaint the text on top. */
void scr_repaint(void)
{
    if (state != SCR_ON)
        return;
    for (UINT32 r = 0; r < rows; r++)
        for (UINT32 c = 0; c < cols; c++)
            shown[r][c] = BLANK(0x07);
    sync();
}

void scr_alert(void)
{
    if (state == SCR_ON)
        attr = 0x4F;
}

/*
 * Called first by the exception handler: make room for the report (~40 lines)
 * and switch to white on red. After ExitBootServices() the OS may run on its
 * own page tables; ours still identity map the framebuffer, so switch back.
 */
void scr_panic(void)
{
    UINT32 need;

    if (state == SCR_STOPPED) {
        paging_activate();
        for (UINT32 r = 0; r < rows; r++)
            for (UINT32 c = 0; c < cols; c++)
                shown[r][c] = UNKNOWN;
        state = SCR_ON;
    }
    if (state != SCR_ON)
        return;
    esc = 0;
    uneed = 0;
    if (cx) {
        cx = 0;
        line_feed();
    }
    need = MIN(40u, rows);
    if (rows - cy < need)
        scroll(need - (rows - cy));
    attr = 0x4F;
    for (UINT32 r = cy; r < rows; r++)
        blank_cells(r, 0, cols);
    sync();
}
