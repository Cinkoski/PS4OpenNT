# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise DXVA2 VideoProcessBlt with injected D3D9 results
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import os
import re
import shlex
import subprocess
from pathlib import Path


ROOT = Path(__file__).resolve().parents[4]
source = (ROOT / "dll/win32/dxva2/main.c").read_text()
entry_points = "\n".join(
    re.search(rf"^static [^\n]+ {name}\(.*?^}}", source, re.M | re.S)[0]
    for name in ("intersect_rect", "video_processor_get_background_color", "video_processor_VideoProcessBlt")
)

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WINAPI
#define TRACE(fmt, iface, rt, params, samples, count, handle) ((void)(iface), (void)(handle))
#define WARN(...) ((void)0)
#define FALSE 0
#define TRUE 1
#define S_OK ((HRESULT)0)
#define E_INVALIDARG ((HRESULT)0x80070057)
#define E_FAIL ((HRESULT)0x80004005)
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#define WINEDDERR_INVALIDRECT ((HRESULT)0x88760096)
#define WINEDDERR_SURFACEBUSY ((HRESULT)0x887601ae)
#define FAILED(hr) ((hr) < 0)
#define D3DCOLOR_XRGB(r, g, b) (0xff000000u | ((D3DCOLOR)(r) << 16) | ((D3DCOLOR)(g) << 8) | (b))
#define D3DTEXF_POINT 1
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))

typedef int32_t HRESULT;
typedef uint32_t D3DCOLOR;
typedef uint8_t BYTE;
typedef int BOOL;
typedef unsigned int UINT;
typedef void *HANDLE;
typedef struct { int32_t left, top, right, bottom; } RECT;
typedef struct { uint16_t Cr, Cb, Y, Alpha; } DXVA2_AYUVSample16;
typedef struct { RECT TargetRect; DXVA2_AYUVSample16 BackgroundColor; } DXVA2_VideoProcessBltParams;
typedef struct IDirectXVideoProcessor IDirectXVideoProcessor;
typedef struct { char value; } IDirect3DSurface9;
typedef struct
{
    unsigned int refs, calls;
    HRESULT get_hr, fill_hr, stretch_hr;
    char trace[8], pixels[6];
} IDirect3DDevice9;
typedef struct { IDirect3DSurface9 *SrcSurface; RECT SrcRect, DstRect; } DXVA2_VideoSample;

static IDirect3DDevice9 device;
static IDirect3DSurface9 target;

static BOOL IsRectEmpty(const RECT *rect)
{
    return rect->left >= rect->right || rect->top >= rect->bottom;
}

static void SetRectEmpty(RECT *rect)
{
    *rect = (RECT){0};
}

static void record(IDirect3DDevice9 *d3d, char op)
{
    assert(d3d == &device && d3d->calls < sizeof(d3d->trace) - 1);
    d3d->trace[d3d->calls++] = op;
}

static HRESULT IDirect3DSurface9_GetDevice(IDirect3DSurface9 *surface, IDirect3DDevice9 **out)
{
    assert(surface == &target && device.refs == 1);
    record(&device, 'G');
    if (FAILED(device.get_hr))
        return device.get_hr;
    ++device.refs;
    *out = &device;
    return S_OK;
}

static HRESULT IDirect3DDevice9_ColorFill(IDirect3DDevice9 *d3d, IDirect3DSurface9 *dst,
        const RECT *rect, D3DCOLOR color)
{
    assert(d3d->refs == 2 && dst == &target && color == 0xff000000);
    assert(!rect->left && !rect->top && rect->bottom == 1 && rect->right <= 4);
    record(d3d, 'F');
    if (IsRectEmpty(rect))
        return WINEDDERR_INVALIDRECT;
    if (FAILED(d3d->fill_hr))
        return d3d->fill_hr;
    memset(d3d->pixels, '_', rect->right);
    return S_OK;
}

static HRESULT IDirect3DDevice9_StretchRect(IDirect3DDevice9 *d3d, IDirect3DSurface9 *src,
        const RECT *src_rect, IDirect3DSurface9 *dst, const RECT *dst_rect, unsigned int filter)
{
    assert(d3d->refs == 2 && dst == &target && filter == D3DTEXF_POINT);
    assert(!src_rect->left && !src_rect->top && src_rect->bottom == 1 && src_rect->right <= 1);
    assert(!dst_rect->top && dst_rect->bottom == 1 && dst_rect->left >= 0 && dst_rect->right <= 5);
    assert(dst_rect->right == dst_rect->left + 1);
    record(d3d, src->value);
    if (IsRectEmpty(src_rect))
        return D3DERR_INVALIDCALL;
    if (src->value == 'B' && FAILED(d3d->stretch_hr))
        return d3d->stretch_hr;
    d3d->pixels[dst_rect->left] = src->value;
    return S_OK;
}

static void IDirect3DDevice9_Release(IDirect3DDevice9 *d3d)
{
    record(d3d, 'R');
    --d3d->refs;
}
"""

tests = r"""
enum geometry { VISIBLE, EMPTY_TARGET, EMPTY_SOURCE };

static BOOL run_case(const char *name, HRESULT get_hr, HRESULT fill_hr, HRESULT stretch_hr,
        enum geometry geometry, HRESULT expected_hr, const char *trace, const char *pixels)
{
    IDirect3DSurface9 inputs[] = {{'A'}, {'X'}, {'B'}, {'C'}};
    DXVA2_VideoSample samples[] =
    {
        {&inputs[0], {0, 0, 1, 1}, {0, 0, 1, 1}},
        {&inputs[1], {0, 0, 1, 1}, {4, 0, 5, 1}},
        {&inputs[2], {0, 0, 1, 1}, {1, 0, 2, 1}},
        {&inputs[3], {0, 0, 1, 1}, {2, 0, 3, 1}},
    };
    DXVA2_VideoProcessBltParams params = {{0, 0, 4, 1}, {0x8000, 0x8000, 0x1000, 0xffff}};
    HRESULT hr;
    BOOL pass;

    device = (IDirect3DDevice9){.refs = 1, .get_hr = get_hr, .fill_hr = fill_hr,
            .stretch_hr = stretch_hr, .pixels = "....."};
    if (geometry == EMPTY_TARGET)
        params.TargetRect.right = 0;
    if (geometry == EMPTY_SOURCE)
        samples[2].SrcRect.right = 0;

    hr = video_processor_VideoProcessBlt(NULL, &target, &params, samples, sizeof(samples) / sizeof(*samples), NULL);
    pass = hr == expected_hr && device.refs == 1 && !strcmp(device.trace, trace) && !strcmp(device.pixels, pixels);
    printf("%s: %s (%08x %s %s refs=%u; expected %08x %s %s refs=1)\n", name, pass ? "PASS" : "FAIL",
            (uint32_t)hr, device.trace, device.pixels, device.refs, (uint32_t)expected_hr, trace, pixels);
    return pass;
}

int main(void)
{
    BOOL pass = TRUE;

    pass &= run_case("visible copies and clipped sample", S_OK, S_OK, S_OK, VISIBLE, S_OK, "GFABCR", "ABC_.");
    pass &= run_case("failed color fill stops copies", S_OK, D3DERR_INVALIDCALL, S_OK, VISIBLE,
            D3DERR_INVALIDCALL, "GFR", ".....");
    pass &= run_case("failed stretch stops later samples", S_OK, S_OK, WINEDDERR_SURFACEBUSY, VISIBLE,
            WINEDDERR_SURFACEBUSY, "GFABR", "A___.");
    pass &= run_case("failed GetDevice has no reference", E_FAIL, S_OK, S_OK, VISIBLE, E_FAIL, "G", ".....");
    pass &= run_case("empty target remains a no-op", S_OK, S_OK, S_OK, EMPTY_TARGET, S_OK, "GFR", ".....");
    pass &= run_case("empty source does not stop later samples", S_OK, S_OK, S_OK, EMPTY_SOURCE,
            S_OK, "GFABCR", "A_C_.");
    return !pass;
}
"""

program = Path(f".dxva2-video-process-blt-host-{os.getpid()}")
try:
    subprocess.run(
        [*shlex.split(os.environ.get("CC", "cc")), "-std=c99", "-Wall", "-Wextra", "-Werror",
         "-x", "c", "-", "-o", str(program)],
        cwd=ROOT, env={**os.environ, "TMPDIR": str(ROOT)},
        input=fixture + entry_points + tests, text=True, check=True,
    )
    raise SystemExit(subprocess.run([f"./{program}"], cwd=ROOT).returncode)
finally:
    (ROOT / program).unlink(missing_ok=True)
