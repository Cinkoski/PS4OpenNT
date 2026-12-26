# PROJECT:     LiberNT API tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Run the D3D9 timestamp-disjoint GetData path without Windows or OpenGL
# COPYRIGHT:   Copyright 2026 LiberNT contributors

import os
import re
import subprocess
import tempfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[4]


def extract(path, signature):
    source = (ROOT / path).read_text()
    return re.search(rf"^{re.escape(signature)}\(.*?^}}", source, re.M | re.S)[0]


fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define TRACE(...) (void)0
#define WARN(...) (void)0
#define WINAPI
#define CDECL
#define S_OK 0
#define S_FALSE 1
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#define WINED3DERR_INVALIDCALL D3DERR_INVALIDCALL
#define WINED3DGETDATA_FLUSH 1
#define SUCCEEDED(hr) ((hr) >= 0)
#define min(a, b) ((a) < (b) ? (a) : (b))

typedef int32_t HRESULT;
typedef int32_t BOOL;
typedef uint32_t UINT, DWORD;
enum wined3d_query_type { WINED3D_QUERY_TYPE_TIMESTAMP_DISJOINT };
enum { QUERY_CREATED, QUERY_SIGNALLED, QUERY_BUILDING };
struct wined3d_device_context
{
    const struct { void (*flush)(struct wined3d_device_context *); } *ops;
};
struct wined3d_device
{
    struct { struct wined3d_device_context c; bool queries_flushed; } *cs;
};
struct wined3d_query
{
    int state;
    unsigned int counter_main, counter_retrieved, data_size;
    bool buffer_object, poll_in_cs;
    const void *data, *map_ptr;
    struct wined3d_device *device;
    const struct { BOOL (*query_poll)(struct wined3d_query *, uint32_t); } *query_ops;
};
struct wined3d_query_data_timestamp_disjoint
{
    uint64_t frequency;
    BOOL disjoint;
};
struct d3d9_query
{
    struct wined3d_query *wined3d_query;
    DWORD data_size;
};
typedef struct d3d9_query IDirect3DQuery9;

static void wined3d_mutex_lock(void) {}
static void wined3d_mutex_unlock(void) {}
static struct d3d9_query *impl_from_IDirect3DQuery9(IDirect3DQuery9 *iface) { return iface; }
static bool wined3d_query_buffer_is_valid(struct wined3d_query *query) { return query->map_ptr != NULL; }
static enum wined3d_query_type wined3d_query_get_type(struct wined3d_query *query)
{
    assert(query);
    return WINED3D_QUERY_TYPE_TIMESTAMP_DISJOINT;
}
"""
fixture += extract("dll/directx/wine/wined3d/query.c", "HRESULT CDECL wined3d_query_get_data")
fixture += "\n" + extract("dll/directx/wine/d3d9/query.c", "static HRESULT WINAPI d3d9_query_GetData")
fixture += r"""
int main(void)
{
    const struct wined3d_query_data_timestamp_disjoint ready = {1000000000, 0};
    struct wined3d_query backend =
    {
        .state = QUERY_BUILDING, .data_size = sizeof(ready), .data = &ready, .poll_in_cs = true,
    };
    struct d3d9_query frontend = {&backend, sizeof(BOOL)};
    DWORD data[] = {0x11223344, 0x55667788};

    assert(d3d9_query_GetData(&frontend, data, sizeof(data), 0) == S_FALSE);
    assert(data[0] == 0x11223344 && data[1] == 0x55667788);
    backend.state = QUERY_SIGNALLED;
    backend.counter_main = 1;
    assert(d3d9_query_GetData(&frontend, data, sizeof(data), 0) == S_FALSE);
    assert(data[0] == 0x11223344 && data[1] == 0x55667788);
    backend.counter_retrieved = 1;
    assert(d3d9_query_GetData(&frontend, data, sizeof(data), 0) == S_OK);
    assert(data[0] == 0 && data[1] == 0x55667788);
    return 0;
}
"""

with tempfile.NamedTemporaryFile(prefix=".d3d9-query-", dir=ROOT, delete=False) as output:
    program = output.name
try:
    subprocess.run(["clang", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-ftrivial-auto-var-init=pattern", "-x", "c", "-", "-o", program],
                   input=fixture, text=True, check=True, env={**os.environ, "TMPDIR": str(ROOT)})
    subprocess.run([program], check=True)
finally:
    Path(program).unlink(missing_ok=True)
