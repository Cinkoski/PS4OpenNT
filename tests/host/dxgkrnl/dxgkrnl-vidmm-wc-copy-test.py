#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

parser = argparse.ArgumentParser()
parser.add_argument('--root', type=Path, required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()

shim = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#define _In_
#define _Out_writes_bytes_(size)
#define _In_reads_bytes_(size)
#define ASSERT assert
#define DECLSPEC_NOINLINE __attribute__((noinline))
#define NT_SUCCESS(status) ((status) >= 0)
#define PAGE_SIZE 4096
#define APC_LEVEL 1
#define PF_SSE4_1_INSTRUCTIONS_AVAILABLE 37
#define XSTATE_MASK_LEGACY_SSE 2
typedef void VOID, *PVOID;
typedef unsigned char UCHAR, *PUCHAR;
typedef uintptr_t ULONG_PTR;
typedef size_t SIZE_T;
typedef int XSTATE_SAVE;
static int saves, restores, save_failed, irql;
static size_t fallback_bytes;
static inline int KeGetCurrentIrql(void) { return irql; }
static inline int ExIsProcessorFeaturePresent(int feature)
{
    assert(feature == PF_SSE4_1_INSTRUCTIONS_AVAILABLE);
    return __builtin_cpu_supports("sse4.1");
}
static inline int RtlGetEnabledExtendedFeatures(int mask) { return mask; }
static inline int KeSaveExtendedProcessorState(int mask, XSTATE_SAVE *state)
{
    assert(mask == XSTATE_MASK_LEGACY_SSE);
    *state = ++saves;
    return save_failed ? -1 : 0;
}
static inline void KeRestoreExtendedProcessorState(XSTATE_SAVE *state)
{
    assert(*state == saves);
    restores++;
}
static inline void RtlCopyMemory(void *to, const void *from, size_t size)
{
    fallback_bytes += size;
    memcpy(to, from, size);
}
'''

test = r'''
static _Alignas(64) UCHAR source[PAGE_SIZE + 64], scratch[PAGE_SIZE + 64];
static void check(size_t offset, size_t length, size_t expected_streamed)
{
    memset(scratch, 0xa5, sizeof(scratch));
    size_t streamed = DxgkpVidMmCopyFromWriteCombined(scratch + 1, source + offset, length);
    assert(streamed == expected_streamed);
    assert(memcmp(scratch + 1, source + offset, length) == 0);
    assert(scratch[0] == 0xa5 && scratch[1 + length] == 0xa5);
}
int main(void)
{
    for (size_t i = 0; i < sizeof(source); ++i)
        source[i] = (UCHAR)(i ^ (i >> 5));
    int supported = !!__builtin_cpu_supports("sse4.1");
    check(0, PAGE_SIZE + 7, supported ? PAGE_SIZE : 0);
    assert(saves == supported && restores == supported);
    assert(fallback_bytes == (supported ? 7 : PAGE_SIZE + 7));
    fallback_bytes = 0;
    check(1, PAGE_SIZE, 0);
    irql = APC_LEVEL + 1;
    check(0, PAGE_SIZE, 0);
    assert(saves == supported && fallback_bytes == 2 * PAGE_SIZE);
    irql = 0;
    save_failed = 1;
    check(0, PAGE_SIZE, 0);
    assert(saves == 2 * supported && restores == supported && fallback_bytes == 3 * PAGE_SIZE);
}
'''

source = args.root / 'drivers/directx/dxgkrnl/vidmm_wc_copy_amd64.c'
with TemporaryDirectory() as directory:
    path = Path(directory)
    (path / 'dxgkrnl_private.h').write_text(shim)
    (path / 'vidmm.h').touch()
    (path / 'test.c').write_text(source.read_text() + test)
    subprocess.run([args.cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-O2',
                    str(path / 'test.c'), '-o', str(path / 'test')], check=True)
    subprocess.run([str(path / 'test')], check=True)
