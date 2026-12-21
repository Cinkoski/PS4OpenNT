#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     DWM redirection allocation handling for WDDM allocation v1/v2
# COPYRIGHT:   Copyright 2026 LiberNT Contributors
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
source = (pathlib.Path(args.root) / "drivers/directx/dxgkrnl/vidmm.c").read_text()


def extract(return_type, name):
    match = re.search(
        r"(?ms)^" + return_type + r"\n" + name + r"\(.*?^\}\n",
        source,
    )
    if not match:
        raise RuntimeError(name + " not found in vidmm.c")
    return match.group(0) + "\n"


fixture = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef unsigned char BOOLEAN;
typedef unsigned int UINT, ULONG;
typedef long LONG, NTSTATUS;
typedef void VOID;
typedef void *PVOID;
typedef uintptr_t ULONG_PTR;
typedef ULONG_PTR D3DKMT_HANDLE;
typedef unsigned long long D3DGPU_VIRTUAL_ADDRESS;
typedef UINT D3DDDI_VIDEO_PRESENT_SOURCE_ID;
typedef NTSTATUS *PNTSTATUS;
typedef int KPROCESSOR_MODE;
#define TRUE 1
#define FALSE 0
#define CONST const
#define _In_
#define _Inout_
#define _Out_
#define NT_SUCCESS(Status) ((Status) >= 0)
#define STATUS_SUCCESS ((NTSTATUS)0)
#define STATUS_INVALID_PARAMETER ((NTSTATUS)-1)
#define STATUS_DEVICE_REMOVED ((NTSTATUS)-2)
#define MAXULONG 0xffffffffU
#define D3DKMT_DEVICEEXECUTION_ACTIVE 1
#define DWM_DX_SURFACE_INFO_MAGIC 0x44574431UL
#define DWM_DX_SURFACE_INFO_VERSION 1U
#define DWM_DX_FORMAT_B8G8R8A8_UNORM 0x57U
#define DXGKP_CA_FLAG_CREATE_RESOURCE 0x1U
#define DXGKP_CA_FLAG_CREATE_SHARED 0x2U

static void RtlZeroMemory(void *p, size_t n) { memset(p, 0, n); }
static void RtlCopyMemory(void *d, const void *s, size_t n) { memcpy(d, s, n); }
static LONG InterlockedCompareExchange(volatile LONG *target, LONG exchange, LONG compare)
{
    LONG old = *target;
    if (old == compare)
        *target = exchange;
    return old;
}

typedef enum _DXGKP_ALLOCATION_INFO_VERSION
{
    DxgkpAllocationInfoVersion1 = 1,
    DxgkpAllocationInfoVersion2 = 2
} DXGKP_ALLOCATION_INFO_VERSION;

typedef union _TEST_ALLOCATION_FLAGS
{
    struct { UINT Value1 : 1; UINT Primary : 1; UINT Reserved : 30; };
    UINT Value;
} TEST_ALLOCATION_FLAGS;

typedef struct _D3DDDI_ALLOCATIONINFO
{
    D3DKMT_HANDLE hAllocation;
    PVOID pSystemMem;
    PVOID pPrivateDriverData;
    UINT PrivateDriverDataSize;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    TEST_ALLOCATION_FLAGS Flags;
} D3DDDI_ALLOCATIONINFO;

typedef struct _D3DDDI_ALLOCATIONINFO2
{
    D3DKMT_HANDLE hAllocation;
    PVOID pSystemMem;
    PVOID pPrivateDriverData;
    UINT PrivateDriverDataSize;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    TEST_ALLOCATION_FLAGS Flags;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
} D3DDDI_ALLOCATIONINFO2;

typedef struct _D3DKMT_CREATEALLOCATION
{
    D3DKMT_HANDLE hResource;
    D3DKMT_HANDLE hGlobalShare;
    PVOID pPrivateRuntimeData;
    UINT PrivateRuntimeDataSize;
    UINT PrivateDriverDataSize;
    UINT NumAllocations;
    union
    {
        D3DDDI_ALLOCATIONINFO *pAllocationInfo;
        D3DDDI_ALLOCATIONINFO2 *pAllocationInfo2;
    };
    union
    {
        struct
        {
            UINT CreateResource : 1;
            UINT CreateShared : 1;
            UINT Reserved : 30;
        };
        UINT Value;
    } Flags;
} D3DKMT_CREATEALLOCATION;

typedef struct _DXGKP_ALLOCATION_INFO_VIEW
{
    D3DKMT_HANDLE hAllocation;
    PVOID pSystemMem;
    PVOID pPrivateDriverData;
    UINT PrivateDriverDataSize;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID VidPnSourceId;
    UINT Flags;
    D3DGPU_VIRTUAL_ADDRESS GpuVirtualAddress;
} DXGKP_ALLOCATION_INFO_VIEW, *PDXGKP_ALLOCATION_INFO_VIEW;

typedef struct _DWM_DX_SHARED_SURFACE_INFO
{
    ULONG Magic;
    ULONG Version;
    ULONG Width;
    ULONG Height;
    ULONG Pitch;
    ULONG Format;
} DWM_DX_SHARED_SURFACE_INFO;

typedef struct _DXGK_REDIRECTION_SURFACE_CREATE
{
    UINT StructSize;
    UINT Width;
    UINT Height;
    UINT Format;
    D3DKMT_HANDLE AllocationHandle;
    D3DKMT_HANDLE ResourceHandle;
    D3DKMT_HANDLE GlobalShare;
} DXGK_REDIRECTION_SURFACE_CREATE;

typedef struct _DXGKRNL_ADAPTER
{
    int Unused;
} DXGKRNL_ADAPTER, *PDXGKRNL_ADAPTER;

typedef struct _DXGKRNL_DEVICE
{
    volatile LONG ExecutionState;
} DXGKRNL_DEVICE, *PDXGKRNL_DEVICE;

static NTSTATUS
DxgkCreateRedirectionSurface(
    PDXGKRNL_ADAPTER Adapter,
    PDXGKRNL_DEVICE Device,
    DXGK_REDIRECTION_SURFACE_CREATE *CreateSurface);
"""

harness = r"""
static unsigned CreateCalls;
static UINT LastWidth;
static UINT LastHeight;
static UINT LastFormat;

static NTSTATUS
DxgkCreateRedirectionSurface(
    PDXGKRNL_ADAPTER Adapter,
    PDXGKRNL_DEVICE Device,
    DXGK_REDIRECTION_SURFACE_CREATE *CreateSurface)
{
    (void)Adapter;
    (void)Device;
    ++CreateCalls;
    LastWidth = CreateSurface->Width;
    LastHeight = CreateSurface->Height;
    LastFormat = CreateSurface->Format;
    CreateSurface->AllocationHandle = (D3DKMT_HANDLE)0xabc;
    CreateSurface->ResourceHandle = (D3DKMT_HANDLE)0xdef;
    CreateSurface->GlobalShare = (D3DKMT_HANDLE)0x123;
    return STATUS_SUCCESS;
}

static void Check(int condition, const char *name, int *failures)
{
    if (!condition)
    {
        printf("FAIL %s\n", name);
        ++*failures;
    }
}

static void CheckVersion(DXGKP_ALLOCATION_INFO_VERSION version, int *failures)
{
    D3DKMT_CREATEALLOCATION Create;
    D3DDDI_ALLOCATIONINFO Info1;
    D3DDDI_ALLOCATIONINFO2 Info2;
    DWM_DX_SHARED_SURFACE_INFO Runtime;
    DXGKRNL_ADAPTER Adapter = {0};
    DXGKRNL_DEVICE Device = {D3DKMT_DEVICEEXECUTION_ACTIVE};
    UINT Dimensions[3] = {640, 480, 32};
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    D3DKMT_HANDLE Handle;

    memset(&Create, 0, sizeof(Create));
    memset(&Info1, 0, sizeof(Info1));
    memset(&Info2, 0, sizeof(Info2));
    memset(&Runtime, 0, sizeof(Runtime));
    Runtime.Magic = DWM_DX_SURFACE_INFO_MAGIC;
    Runtime.Version = DWM_DX_SURFACE_INFO_VERSION;
    Runtime.Width = Dimensions[0];
    Runtime.Height = Dimensions[1];
    Runtime.Pitch = Dimensions[0] * sizeof(ULONG);
    Runtime.Format = DWM_DX_FORMAT_B8G8R8A8_UNORM;
    Create.pPrivateRuntimeData = &Runtime;
    Create.PrivateRuntimeDataSize = sizeof(Runtime);
    Create.NumAllocations = 1;
    Create.Flags.CreateResource = 1;
    Create.Flags.CreateShared = 1;
    if (version == DxgkpAllocationInfoVersion1)
    {
        Info1.pPrivateDriverData = Dimensions;
        Info1.PrivateDriverDataSize = sizeof(Dimensions);
        Create.pAllocationInfo = &Info1;
    }
    else
    {
        Info2.pPrivateDriverData = Dimensions;
        Info2.PrivateDriverDataSize = sizeof(Dimensions);
        Create.pAllocationInfo2 = &Info2;
    }

    CreateCalls = 0;
    Check(DxgkpCreateDwmRedirectionAllocation(
              &Create, version, &Adapter, &Device, &Status),
          version == DxgkpAllocationInfoVersion1
              ? "v1 DWM request recognized"
              : "v2 DWM request recognized",
          failures);
    Check(NT_SUCCESS(Status), "DWM request succeeds", failures);
    Check(CreateCalls == 1, "redirection surface created once", failures);
    Check(LastWidth == 640 && LastHeight == 480 &&
              LastFormat == DWM_DX_FORMAT_B8G8R8A8_UNORM,
          "dimensions forwarded to redirection surface",
          failures);
    Handle = version == DxgkpAllocationInfoVersion1
        ? Info1.hAllocation
        : Info2.hAllocation;
    Check(Handle == (D3DKMT_HANDLE)0xabc,
          "allocation handle written through the selected ABI",
          failures);
    Check(Create.hResource == (D3DKMT_HANDLE)0xdef &&
              Create.hGlobalShare == (D3DKMT_HANDLE)0x123,
          "resource and share handles published",
          failures);
}

int main(void)
{
    D3DKMT_CREATEALLOCATION Create;
    D3DDDI_ALLOCATIONINFO2 Info;
    DWM_DX_SHARED_SURFACE_INFO Runtime;
    DXGKRNL_ADAPTER Adapter = {0};
    DXGKRNL_DEVICE Device = {D3DKMT_DEVICEEXECUTION_ACTIVE};
    UINT Dimensions[3] = {320, 200, 32};
    NTSTATUS Status;
    int Failures = 0;

    CheckVersion(DxgkpAllocationInfoVersion1, &Failures);
    CheckVersion(DxgkpAllocationInfoVersion2, &Failures);

    memset(&Create, 0, sizeof(Create));
    memset(&Info, 0, sizeof(Info));
    memset(&Runtime, 0, sizeof(Runtime));
    Runtime.Magic = DWM_DX_SURFACE_INFO_MAGIC;
    Runtime.Version = DWM_DX_SURFACE_INFO_VERSION;
    Runtime.Width = Dimensions[0];
    Runtime.Height = Dimensions[1];
    Runtime.Pitch = Dimensions[0] * sizeof(ULONG);
    Runtime.Format = DWM_DX_FORMAT_B8G8R8A8_UNORM;
    Info.pPrivateDriverData = Dimensions;
    Info.PrivateDriverDataSize = sizeof(Dimensions);
    Info.Flags.Value = 1;
    Create.pPrivateRuntimeData = &Runtime;
    Create.PrivateRuntimeDataSize = sizeof(Runtime);
    Create.NumAllocations = 1;
    Create.Flags.CreateResource = 1;
    Create.Flags.CreateShared = 1;
    Create.pAllocationInfo2 = &Info;

    CreateCalls = 0;
    Status = STATUS_SUCCESS;
    Check(DxgkpCreateDwmRedirectionAllocation(
              &Create, DxgkpAllocationInfoVersion2, &Adapter, &Device, &Status),
          "invalid v2 allocation flags are handled as DWM",
          &Failures);
    Check(Status == STATUS_INVALID_PARAMETER && CreateCalls == 0,
          "invalid v2 fields are rejected before miniport creation",
          &Failures);

    printf("%s: %d failure(s)\n", Failures ? "FAIL" : "PASS", Failures);
    return Failures != 0;
}
"""

program = fixture
program += extract("static VOID", "DxgkpReadAllocationInfo")
program += extract("static VOID", "DxgkpSetAllocationHandle")
program += extract("static BOOLEAN", "DxgkpCreateDwmRedirectionAllocation")
program += harness
with tempfile.TemporaryDirectory() as temp:
    path = pathlib.Path(temp) / "test.c"
    binary = pathlib.Path(temp) / "test"
    path.write_text(program)
    subprocess.run(
        [args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-function",
         "-o", str(binary), str(path)],
        check=True,
    )
    sys.exit(subprocess.run([str(binary)]).returncode)
