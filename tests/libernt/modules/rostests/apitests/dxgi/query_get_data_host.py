#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the real native D3D11 GetData flag forwarding with a mock UMD."""

import os
from pathlib import Path
import re
import shlex
import subprocess
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[4]
source = (root / "dll/directx/wine/d3d11/native.cpp").read_text()
entry = re.search(r"^HRESULT STDMETHODCALLTYPE NativeContext::GetData\(.*?^\}", source, re.M | re.S)
if not entry:
    raise SystemExit("NativeContext::GetData not found")
limits = "\n".join(re.findall(r"^#define NATIVE_QUERY_\w+ .+", source, re.M))

fixture = r"""
#include <cassert>
#include <cstdio>

#define STDMETHODCALLTYPE
using UINT = unsigned int;
using HRESULT = int;
constexpr HRESULT S_OK = 0, S_FALSE = 1, E_INVALIDARG = -1;
constexpr HRESULT DXGI_ERROR_INVALID_CALL = -2, DXGI_DDI_ERR_WASSTILLDRAWING = -3;
constexpr HRESULT DXGI_ERROR_WAS_STILL_DRAWING = -4, DXGI_ERROR_DEVICE_REMOVED = -5;
constexpr UINT D3D11_ASYNC_GETDATA_DONOTFLUSH = 1, D3D11_QUERY_MISC_PREDICATEHINT = 1;

struct NativeDevice;
struct NativeLock { explicit NativeLock(NativeDevice *) {} };
struct ID3D11Asynchronous {};
struct ID3D11Query : ID3D11Asynchronous {};
struct NativeQuery : ID3D11Query
{
    struct { UINT MiscFlags = 0; } desc;
    NativeDevice *device = nullptr;
    UINT handle = 7, data_size = sizeof(int);
    bool ended = true;
#ifdef NATIVE_QUERY_POLLS_BEFORE_FLUSH
    UINT pending_polls = 0;
#endif
};
struct NativeDevice
{
    struct { void (*pfnQueryGetData)(NativeDevice *, UINT, void *, UINT, UINT); } functions;
    NativeDevice *driver_device = this;
    HRESULT operation_error = S_OK, failure = S_OK;
    UINT calls = 0, flushes = 0;
    void BeginCall() { operation_error = S_OK; }
};
struct NativeContext
{
    NativeDevice *device;
    bool deferred = false;
    HRESULT GetData(ID3D11Asynchronous *, void *, UINT, UINT);
};

static void QueryGetData(NativeDevice *d, UINT handle, void *data, UINT size, UINT flags)
{
    assert(handle == 7 && (size == 0 ? !data : size == sizeof(int) && data));
    ++d->calls;
    if (d->failure != S_OK)
        d->operation_error = d->failure;
    else if (flags == D3D11_ASYNC_GETDATA_DONOTFLUSH)
        d->operation_error = DXGI_DDI_ERR_WASSTILLDRAWING;
    else
    {
        assert(!flags);
        ++d->flushes;
        if (data) *static_cast<int *>(data) = 1;
    }
}
"""

cases = r"""
int main()
{
    NativeDevice device{{QueryGetData}};
    NativeContext context{&device};
    NativeQuery query;
    query.device = &device;
    int data = 42;
    for (UINT i = 0; i < 512; ++i)
    {
        auto hr = context.GetData(&query, &data, sizeof(data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
        if (hr != S_FALSE || data != 42 || device.flushes)
        {
            std::fprintf(stderr, "no-flush poll %u: status %d, output %d, flushes %u\n", i + 1,
                    hr, data, device.flushes);
            return 1;
        }
    }
    assert(device.calls == 512);
    assert(context.GetData(&query, &data, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_FALSE);
    assert(data == 42 && !device.flushes);
    assert(context.GetData(&query, &data, sizeof(data), 0) == S_OK);
    assert(data == 1 && device.flushes == 1);
    device.failure = DXGI_ERROR_DEVICE_REMOVED;
    data = 42;
    assert(context.GetData(&query, &data, sizeof(data), 0) == DXGI_ERROR_DEVICE_REMOVED);
    assert(data == 42 && device.flushes == 1);
}
"""

with TemporaryDirectory(prefix="native-query-") as directory:
    test = Path(directory) / "query.cpp"
    executable = test.with_suffix("")
    test.write_text(limits + "\n" + fixture + "\n" + entry.group() + "\n" + cases)
    subprocess.run([*shlex.split(os.environ.get("CXX", "c++")), "-std=c++14", "-Wall", "-Wextra",
                    "-Werror", str(test), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
