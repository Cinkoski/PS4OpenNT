# PROJECT:     LiberNT API tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise the D3D8 CopyRects entry point with host-side blit failures
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import os
import re
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[4]
DEVICE = ROOT / "dll/directx/wine/d3d8/device.c"
entry_point = re.search(r"^static HRESULT WINAPI d3d8_device_CopyRects\(.*?^}", DEVICE.read_text(), re.M | re.S)
if not entry_point:
    raise SystemExit(f"CopyRects entry point not found in {DEVICE}")

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TRACE(...) (void)0
#define WARN(...) (void)0
#define WINAPI
#define D3D_OK ((HRESULT)0)
#define WINED3D_OK D3D_OK
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#define WINEDDERR_SURFACEBUSY ((HRESULT)0x887601ae)
#define FAILED(hr) ((hr) < 0)
#define WINED3D_BIND_DEPTH_STENCIL 0x40
#define WINED3D_TEXF_POINT 1
#define SIZE 16

typedef int32_t HRESULT;
typedef unsigned int UINT;
typedef struct { int32_t left, top, right, bottom; } RECT;
typedef struct { int32_t x, y; } POINT;
enum wined3d_format_id { WINED3DFMT_B8G8R8A8_UNORM };
struct wined3d_sub_resource_desc
{
    unsigned int width, height, bind_flags;
    enum wined3d_format_id format;
};
struct wined3d_texture { uint32_t pixels[SIZE][SIZE]; };
struct wined3d_device_context { int unused; };
struct d3d8_device { struct wined3d_device_context *immediate_context; };
struct d3d8_surface { struct wined3d_texture *wined3d_texture; unsigned int sub_resource_idx; };
typedef struct d3d8_device IDirect3DDevice8;
typedef struct d3d8_surface IDirect3DSurface8;

static bool locked;
static unsigned int calls, fail_call;

static struct d3d8_device *impl_from_IDirect3DDevice8(IDirect3DDevice8 *iface) { return iface; }
static struct d3d8_surface *unsafe_impl_from_IDirect3DSurface8(IDirect3DSurface8 *iface) { return iface; }
static void wined3d_mutex_lock(void) { assert(!locked); locked = true; }
static void wined3d_mutex_unlock(void) { assert(locked); locked = false; }

static HRESULT wined3d_texture_get_sub_resource_desc(const struct wined3d_texture *texture,
        unsigned int idx, struct wined3d_sub_resource_desc *desc)
{
    assert(locked && texture && idx < 2);
    *desc = (struct wined3d_sub_resource_desc){SIZE, SIZE, 0, WINED3DFMT_B8G8R8A8_UNORM};
    return WINED3D_OK;
}

static HRESULT wined3d_device_context_blt(struct wined3d_device_context *context,
        struct wined3d_texture *dst, unsigned int dst_idx, const RECT *dst_rect,
        struct wined3d_texture *src, unsigned int src_idx, const RECT *src_rect,
        unsigned int flags, const void *fx, unsigned int filter)
{
    int32_t y, width = src_rect->right - src_rect->left, height = src_rect->bottom - src_rect->top;

    assert(locked && context && dst != src && dst_idx == 0 && src_idx == 1);
    assert(!flags && !fx && filter == WINED3D_TEXF_POINT);
    assert(src_rect->left >= 0 && src_rect->top >= 0 && src_rect->right <= SIZE && src_rect->bottom <= SIZE);
    assert(dst_rect->left >= 0 && dst_rect->top >= 0 && dst_rect->right <= SIZE && dst_rect->bottom <= SIZE);
    assert(width > 0 && width == dst_rect->right - dst_rect->left);
    assert(height > 0 && height == dst_rect->bottom - dst_rect->top);

    if (++calls == fail_call)
        return WINEDDERR_SURFACEBUSY;

    for (y = 0; y < height; ++y)
        memcpy(&dst->pixels[dst_rect->top + y][dst_rect->left],
                &src->pixels[src_rect->top + y][src_rect->left], width * sizeof(uint32_t));
    return WINED3D_OK;
}
"""
fixture += entry_point[0] + r"""

int main(void)
{
    static const RECT rects[] = {{1, 2, 4, 5}, {5, 2, 8, 5}, {9, 2, 12, 5}};
    static const POINT points[] = {{1, 8}, {6, 8}, {11, 8}};
    static const struct
    {
        const char *name;
        UINT rect_count;
        const POINT *dst_points;
        unsigned int fail_call, expected_calls, copied_rects;
    } tests[] =
    {
        {"full copy",             0, NULL,   0, 1, 0},
        {"full copy rejected",    0, NULL,   1, 1, 0},
        {"translated copies",     3, points, 0, 3, 3},
        {"second copy rejected",  3, points, 2, 2, 1},
        {"no points, rejected",   3, NULL,   1, 1, 0},
    };
    struct wined3d_device_context context;
    struct d3d8_device device = {&context};
    struct wined3d_texture src_texture, dst_texture;
    struct d3d8_surface src = {&src_texture, 1}, dst = {&dst_texture, 0};
    unsigned int i, x, y, failures = 0;

    for (y = 0; y < SIZE; ++y)
        for (x = 0; x < SIZE; ++x)
            src_texture.pixels[y][x] = 0xff000000u | (y * SIZE + x);

    for (i = 0; i < sizeof(tests) / sizeof(*tests); ++i)
    {
        struct wined3d_texture expected = {0};
        HRESULT hr, expected_hr = tests[i].fail_call ? D3DERR_INVALIDCALL : D3D_OK;
        unsigned int j;
        bool pass;

        calls = 0;
        fail_call = tests[i].fail_call;
        memset(&dst_texture, 0, sizeof(dst_texture));
        if (!tests[i].rect_count && !fail_call)
            expected = src_texture;
        for (j = 0; j < tests[i].copied_rects; ++j)
            for (y = 0; y < 3; ++y)
                memcpy(&expected.pixels[8 + y][1 + 5 * j],
                        &src_texture.pixels[2 + y][1 + 4 * j], 3 * sizeof(uint32_t));

        hr = d3d8_device_CopyRects(&device, &src, tests[i].rect_count ? rects : NULL,
                tests[i].rect_count, &dst, tests[i].dst_points);
        pass = hr == expected_hr && calls == tests[i].expected_calls && !locked
                && !memcmp(dst_texture.pixels, expected.pixels, sizeof(expected.pixels));
        printf("%s: %s (hr %#010x, %u blit(s))\n", pass ? "PASS" : "FAIL",
                tests[i].name, (uint32_t)hr, calls);
        failures += !pass;
    }

    return failures != 0;
}
"""

with tempfile.NamedTemporaryFile(prefix=".d3d8-copy-rects-", dir=ROOT, delete=False) as output:
    program = Path(output.name)
try:
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-x", "c", "-", "-o", str(program)],
                   input=fixture, text=True, check=True, env={**os.environ, "TMPDIR": str(ROOT)})
    raise SystemExit(subprocess.run([str(program)]).returncode)
finally:
    program.unlink(missing_ok=True)
