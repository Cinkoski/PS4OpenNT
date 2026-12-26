# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     DirectDraw clip-list size and data errors
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import os
import re
import shlex
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[4]
source = (root / "dll/directx/wine/ddraw/clipper.c").read_text()
entry_point = re.search(
    r"^static HRESULT WINAPI ddraw_clipper_GetClipList\(.*?^}", source, re.M | re.S
)[0]
prefix = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define WINAPI
#define TRACE(...)
#define WARN(...)
#define ERR(...)
#define ERROR 0
#define RGN_AND 1
#define DD_OK 0
#define DDERR_GENERIC ((HRESULT)0x80004005)
#define DDERR_INVALIDPARAMS ((HRESULT)0x80070057)
#define DDERR_NOCLIPLIST ((HRESULT)0x887601cd)
#define DDERR_REGIONTOOSMALL ((HRESULT)0x88760236)
#define E_FAIL DDERR_GENERIC

typedef int32_t HRESULT;
typedef uint32_t DWORD;
typedef void *HRGN;
typedef struct { int32_t left, top, right, bottom; } RECT;
typedef struct { unsigned char bytes[48]; } RGNDATA;
struct ddraw_clipper { void *window; HRGN region; };
typedef struct ddraw_clipper IDirectDrawClipper;
static int region_storage, read_fails, locks;

static struct ddraw_clipper *impl_from_IDirectDrawClipper(IDirectDrawClipper *iface) { return iface; }
static int ddraw_clipper_is_valid(struct ddraw_clipper *clipper) { return !!clipper; }
static void wined3d_mutex_lock(void) { assert(locks++ == 0); }
static void wined3d_mutex_unlock(void) { assert(--locks == 0); }
static HRGN get_window_region(void *window) { return window; }
static HRGN CreateRectRgnIndirect(const RECT *rect) { (void)rect; return &region_storage; }
static int CombineRgn(HRGN dst, HRGN src, HRGN clip, int mode) { return dst && src && clip && mode == RGN_AND; }
static void DeleteObject(HRGN region) { assert(region == &region_storage); }
static DWORD GetRegionData(HRGN region, DWORD count, RGNDATA *data)
{
    assert(locks && region == &region_storage);
    if (!data) return sizeof(RGNDATA);
    if (count < sizeof(RGNDATA) || read_fails) return 0;
    memset(data, 0x5a, sizeof(*data));
    return sizeof(*data);
}
"""
test = r"""
int main(void)
{
    IDirectDrawClipper clipper = {NULL, &region_storage};
    RGNDATA region = {{0}};
    DWORD size = 0;
    assert(ddraw_clipper_GetClipList(&clipper, NULL, NULL, &size) == DD_OK);
    assert(size == sizeof(region) && !locks);

    size--;
    assert(ddraw_clipper_GetClipList(&clipper, NULL, &region, &size) == DDERR_REGIONTOOSMALL);
    assert(!region.bytes[0] && !locks);

    size = sizeof(region);
    assert(ddraw_clipper_GetClipList(&clipper, NULL, &region, &size) == DD_OK);
    assert(size == sizeof(region) && region.bytes[0] == 0x5a && region.bytes[size - 1] == 0x5a && !locks);

    read_fails = 1;
    assert(ddraw_clipper_GetClipList(&clipper, NULL, &region, &size) == DDERR_GENERIC);
    assert(!locks);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix=".clipper-check-", dir=root) as temp:
    exe = str(Path(temp) / "clipper")
    cc = shlex.split(os.environ.get("CC", "cc"))
    subprocess.run(
        [*cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-xc", "-", "-o", exe],
        input=prefix + entry_point + test, text=True, check=True,
    )
    subprocess.run([exe], check=True)
