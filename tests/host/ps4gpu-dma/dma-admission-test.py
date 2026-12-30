#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", type=Path, required=True)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

driver = args.root / "drivers/directx/ps4gpu"
gmc = (driver / "ps4_gmc7.c").read_text()
gmc_header = (driver / "ps4_gmc7.h").read_text()
sdma = (driver / "ps4_sdma.c").read_text()
gfx = (driver / "ps4_gfx7.c").read_text()
uvd = (driver / "ps4_uvd.c").read_text()
platform = (driver / "platform_ps4gpu.c").read_text()

names = (
    "Ps4Gmc7AcquireDmaAdmission",
    "Ps4Gmc7ReleaseDmaAdmission",
    "Ps4Gmc7SealDmaAdmission",
    "Ps4Gmc7UnsealDmaAdmission",
)
functions = []
for name in names:
    match = re.search(
        rf"^(?:BOOLEAN|VOID)\n{name}\(.*?^\}}",
        gmc,
        re.MULTILINE | re.DOTALL,
    )
    if not match:
        raise RuntimeError(f"missing {name}")
    functions.append(match.group())

for function in ("Ps4SdmaCopyLinearInternal", "Ps4SdmaCopy2DWithWait",
                 "Ps4SdmaFillWithWait", "Ps4SdmaSubmitIbInternal"):
    body = re.search(
        rf"^(?:static )?NTSTATUS\n{function}\(.*?^\}}",
        sdma,
        re.MULTILINE | re.DOTALL,
    ).group()
    assert "Ps4Gmc7AcquireDmaAdmissionStatus" in body
    assert "Ps4Gmc7ReleaseDmaAdmission" in body
batch_begin = re.search(
    r"^NTSTATUS\nPs4SdmaBatchBegin\(.*?^\}", sdma, re.MULTILINE | re.DOTALL
).group()
batch_commit = re.search(
    r"^NTSTATUS\nPs4SdmaBatchCommit\(.*?^\}", sdma, re.MULTILINE | re.DOTALL
).group()
batch_abort = re.search(
    r"^VOID\nPs4SdmaBatchAbort\(.*?^\}", sdma, re.MULTILINE | re.DOTALL
).group()
assert "Ps4Gmc7AcquireDmaAdmissionStatus" in batch_begin
assert "Ps4Gmc7ReleaseDmaAdmission" in batch_commit
assert "Ps4Gmc7ReleaseDmaAdmission" in batch_abort

gfx_submit = re.search(
    r"^NTSTATUS\nPs4Gfx7SubmitIbWithWait\(.*?^\}",
    gfx,
    re.MULTILINE | re.DOTALL,
).group()
gfx_nonblock = re.search(
    r"^NTSTATUS\nPs4Gfx7SubmitIbsNonBlocking\(.*?^\}",
    gfx,
    re.MULTILINE | re.DOTALL,
).group()
for body in (gfx_submit, gfx_nonblock):
    assert "Ps4Gmc7AcquireDmaAdmissionStatus" in body
    assert "Ps4Gmc7ReleaseDmaAdmission" in body

admission_status = re.search(
    r"^static __inline NTSTATUS\n"
    r"Ps4Gmc7AcquireDmaAdmissionStatus\(.*?^\}",
    gmc_header,
    re.MULTILINE | re.DOTALL,
).group()

uvd_publish = re.search(
    r"^static NTSTATUS\nPs4UvdPublishLiverpoolBatch\(.*?^\}",
    uvd,
    re.MULTILINE | re.DOTALL,
).group()
assert "Ps4Gmc7AcquireDmaAdmission" in uvd_publish
assert uvd_publish.count("Ps4Gmc7ReleaseDmaAdmission") >= 3

escape = re.search(
    r"^NTSTATUS\nSoftGpuPlatformEscape\(.*?^\}",
    platform,
    re.MULTILINE | re.DOTALL,
).group()
assert re.search(
    r"Hdr->Op == PS4GPU_ESCAPE_OP_PRESENT_BO.*?"
    r"ExAcquireRundownProtection\(&Device->ScanoutRundown\).*?"
    r"KeWaitForSingleObject\(&Device->ScanoutMutex",
    escape,
    re.DOTALL,
)

fixture = r"""
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#define _Inout_
#define BOOLEAN int
#define FALSE 0
#define TRUE 1
#define VOID void
#define LONG int32_t
#define ULONG uint32_t
#define ULONGLONG uint64_t
#define NTSTATUS int
#define STATUS_SUCCESS 0
#define STATUS_DEVICE_BUSY (-2)
#define STATUS_DEVICE_NOT_READY (-3)
#define PASSIVE_LEVEL 0
#define KernelMode 0
#define Ps4GpuLog(...) ((void)0)
#define PS4_GMC7_DMA_ADMISSION_SEALED 0x80000000UL
#define PS4_GMC7_DMA_ADMISSION_COUNT 0x7fffffffUL
#define ASSERT assert
typedef struct {
    int64_t QuadPart;
} LARGE_INTEGER;
typedef struct {
    int GartMdlInvalidationFailed;
    volatile LONG DmaAdmissionState;
} PS4_GMC7_STATE, *PPS4_GMC7_STATE;
static LONG InterlockedCompareExchange(volatile LONG *p, LONG value, LONG compare)
{
    LONG expected = compare;
    __atomic_compare_exchange_n(p, &expected, value, 0,
                                 __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}
static LONG InterlockedDecrement(volatile LONG *p)
{
    return __atomic_fetch_sub(p, 1, __ATOMIC_SEQ_CST) - 1;
}
static void KeMemoryBarrier(void) { __sync_synchronize(); }
static int KeGetCurrentIrql(void) { return PASSIVE_LEVEL; }
static uint64_t KeQueryInterruptTime(void)
{
    struct timespec now;
    assert(clock_gettime(CLOCK_MONOTONIC, &now) == 0);
    return (uint64_t)now.tv_sec * 10000000ULL +
           (uint64_t)now.tv_nsec / 100ULL;
}
static void KeDelayExecutionThread(int mode, int alertable, LARGE_INTEGER *delay)
{
    struct timespec wait = {0, (time_t)(-delay->QuadPart * 100)};
    (void)mode; (void)alertable;
    nanosleep(&wait, NULL);
}
static VOID Ps4Gmc7ReleaseDmaAdmission(PPS4_GMC7_STATE Gmc);
""" + "\n".join(functions) + "\n" + admission_status + r"""
typedef struct { PS4_GMC7_STATE *gmc; int entered; int done; } seal_args;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t condition = PTHREAD_COND_INITIALIZER;
static void *seal_worker(void *opaque)
{
    seal_args *args = opaque;
    pthread_mutex_lock(&lock);
    args->entered = 1;
    pthread_cond_signal(&condition);
    pthread_mutex_unlock(&lock);
    assert(Ps4Gmc7SealDmaAdmission(args->gmc));
    pthread_mutex_lock(&lock);
    args->done = 1;
    pthread_cond_signal(&condition);
    pthread_mutex_unlock(&lock);
    return NULL;
}
int main(void)
{
    PS4_GMC7_STATE gmc = {0};
    pthread_t thread;
    seal_args args = {.gmc=&gmc};
    struct timespec wait = {0, 5000000};

    assert(Ps4Gmc7AcquireDmaAdmission(&gmc));
    assert((ULONG)gmc.DmaAdmissionState == 1);
    assert(Ps4Gmc7AcquireDmaAdmission(&gmc));
    assert((ULONG)gmc.DmaAdmissionState == 2);
    Ps4Gmc7ReleaseDmaAdmission(&gmc);
    assert(pthread_create(&thread, NULL, seal_worker, &args) == 0);
    pthread_mutex_lock(&lock);
    while (!args.entered)
        pthread_cond_wait(&condition, &lock);
    pthread_mutex_unlock(&lock);
    nanosleep(&wait, NULL);
    assert(!args.done);
    assert(!Ps4Gmc7AcquireDmaAdmission(&gmc));
    Ps4Gmc7ReleaseDmaAdmission(&gmc);
    assert(pthread_join(thread, NULL) == 0);
    assert(args.done);
    assert((ULONG)gmc.DmaAdmissionState == PS4_GMC7_DMA_ADMISSION_SEALED);
    assert(!Ps4Gmc7AcquireDmaAdmission(&gmc));
    assert(Ps4Gmc7AcquireDmaAdmissionStatus(&gmc) == STATUS_DEVICE_BUSY);
    Ps4Gmc7UnsealDmaAdmission(&gmc);
    assert(Ps4Gmc7AcquireDmaAdmissionStatus(&gmc) == STATUS_SUCCESS);
    Ps4Gmc7ReleaseDmaAdmission(&gmc);

    gmc.GartMdlInvalidationFailed = 1;
    assert(!Ps4Gmc7AcquireDmaAdmission(&gmc));
    assert(Ps4Gmc7AcquireDmaAdmissionStatus(&gmc) == STATUS_DEVICE_NOT_READY);
    assert(!Ps4Gmc7SealDmaAdmission(&gmc));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "dma-admission.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-pthread",
         "-Wall", "-Wextra", "-Werror", str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
