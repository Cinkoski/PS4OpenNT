# PROJECT:     LiberNT API tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Exercise the D3D9 render target readback entry point on a Linux host
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import os
import re
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[4]
DEVICE = ROOT / "dll/directx/wine/d3d9/device.c"
ENTRY_POINT = re.search(
    r"^static HRESULT WINAPI d3d9_device_GetRenderTargetData\(.*?^}", DEVICE.read_text(), re.M | re.S
)[0]
GET_POOL = re.search(
    r"^static inline D3DPOOL d3dpool_from_wined3daccess\(.*?^}",
    DEVICE.with_name("d3d9_private.h").read_text(), re.M | re.S
)[0]

fixture = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#define TRACE(...) (void)0
#define WINAPI
#define D3D_OK ((HRESULT)0)
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#define FAILED(hr) ((hr) < 0)
#define WINED3D_TEXF_POINT 1
#define WINED3D_BIND_RENDER_TARGET 1u
#define WINED3D_RESOURCE_ACCESS_GPU 1u
#define WINED3D_RESOURCE_ACCESS_CPU 2u
#define WINED3DUSAGE_MANAGED 1u
#define WINED3DUSAGE_SCRATCH 2u

typedef int32_t HRESULT;
typedef struct { int32_t left, top, right, bottom; } RECT;
typedef enum { D3DPOOL_DEFAULT, D3DPOOL_MANAGED, D3DPOOL_SYSTEMMEM, D3DPOOL_SCRATCH } D3DPOOL;
struct wined3d_sub_resource_desc
{
    unsigned int width, height, multisample_type, format, bind_flags, access, usage;
};
struct wined3d_texture
{
    struct wined3d_sub_resource_desc levels[2];
    uint32_t pixel;
};
struct d3d9_surface { struct wined3d_texture *wined3d_texture; unsigned int sub_resource_idx; };
struct d3d9_device { void *immediate_context; };
typedef struct d3d9_surface IDirect3DSurface9;
typedef struct d3d9_device IDirect3DDevice9Ex;

static unsigned int locked, blits;

static struct d3d9_device *impl_from_IDirect3DDevice9Ex(IDirect3DDevice9Ex *iface) { return iface; }
static struct d3d9_surface *unsafe_impl_from_IDirect3DSurface9(IDirect3DSurface9 *iface) { return iface; }
static void SetRect(RECT *rect, int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    *rect = (RECT){left, top, right, bottom};
}

static HRESULT d3d9_surface_prepare_dxva_composition(struct d3d9_surface *surface, unsigned int flags)
{
    assert(surface && !flags && !locked);
    return D3D_OK;
}

static HRESULT d3d9_surface_prepare_dxva_fallback(struct d3d9_surface *surface, unsigned int flags)
{
    assert(surface && !flags && !locked);
    return D3D_OK;
}

static void wined3d_mutex_lock(void) { assert(!locked); locked = 1; }
static void wined3d_mutex_unlock(void) { assert(locked); locked = 0; }

static HRESULT wined3d_texture_get_sub_resource_desc(const struct wined3d_texture *texture,
        unsigned int idx, struct wined3d_sub_resource_desc *desc)
{
    assert(locked && idx < 2);
    *desc = texture->levels[idx];
    return D3D_OK;
}

static HRESULT wined3d_device_context_blt(void *context,
        struct wined3d_texture *dst, unsigned int dst_idx, const RECT *dst_rect,
        struct wined3d_texture *src, unsigned int src_idx, const RECT *src_rect,
        unsigned int flags, const void *fx, unsigned int filter)
{
    assert(locked && context && !flags && !fx && filter == WINED3D_TEXF_POINT);
    assert(!dst_rect->left && !dst_rect->top && !src_rect->left && !src_rect->top);
    assert(dst_rect->right == (int32_t)dst->levels[dst_idx].width);
    assert(dst_rect->bottom == (int32_t)dst->levels[dst_idx].height);
    assert(src_rect->right == (int32_t)src->levels[src_idx].width);
    assert(src_rect->bottom == (int32_t)src->levels[src_idx].height);
    ++blits;
    dst->pixel = src->pixel;
    return D3D_OK;
}
"""
fixture += GET_POOL + "\n" + ENTRY_POINT
fixture += r"""

int main(void)
{
    static const struct
    {
        unsigned int width, height, samples, dst_format, src_bind, src_access, dst_access, dst_usage;
        HRESULT result;
    }
    tests[] =
    {
        {64, 32, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {32, 64, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 2, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 0, 2, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 0, 1, 0, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_CPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_GPU, 0, D3DERR_INVALIDCALL},
        {64, 64, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, WINED3DUSAGE_SCRATCH, D3DERR_INVALIDCALL},
        {64, 64, 0, 1, WINED3D_BIND_RENDER_TARGET, WINED3D_RESOURCE_ACCESS_GPU,
                WINED3D_RESOURCE_ACCESS_CPU, 0, D3D_OK},
    };
    struct d3d9_device device = {&device};
    struct wined3d_texture src_texture = {
        .levels = {{.width = 128, .height = 128}, {.width = 64, .height = 64}},
        .pixel = 0xff123456,
    };
    struct wined3d_texture dst_texture = {0};
    struct d3d9_surface src = {&src_texture, 1};
    struct d3d9_surface dst = {&dst_texture, 0};
    unsigned int i;

    for (i = 0; i < sizeof(tests) / sizeof(*tests); ++i)
    {
        HRESULT hr;

        src_texture.levels[1].format = 1;
        src_texture.levels[1].bind_flags = tests[i].src_bind;
        src_texture.levels[1].access = tests[i].src_access;
        src_texture.levels[1].multisample_type = tests[i].samples;
        dst_texture.levels[0].width = tests[i].width;
        dst_texture.levels[0].height = tests[i].height;
        dst_texture.levels[0].format = tests[i].dst_format;
        dst_texture.levels[0].access = tests[i].dst_access;
        dst_texture.levels[0].usage = tests[i].dst_usage;
        dst_texture.pixel = 0x11223344;
        blits = 0;
        hr = d3d9_device_GetRenderTargetData(&device, &src, &dst);
        fprintf(stderr, "GetRenderTargetData case %u: 0x%08x, %u blit(s)\n", i, (uint32_t)hr, blits);
        assert(hr == tests[i].result);
        assert(!locked && blits == (hr == D3D_OK));
        assert(dst_texture.pixel == (hr == D3D_OK ? src_texture.pixel : 0x11223344));
    }
    return 0;
}
"""

with tempfile.NamedTemporaryFile(prefix=".d3d9-readback-", dir=ROOT, delete=False) as output:
    program = output.name
try:
    subprocess.run(["clang", "-std=c11", "-Wall", "-Wextra", "-Werror", "-D__REACTOS__",
                    "-x", "c", "-", "-o", program],
                   input=fixture, text=True, check=True, env={**os.environ, "TMPDIR": str(ROOT)})
    subprocess.run([program], check=True)
finally:
    Path(program).unlink(missing_ok=True)
