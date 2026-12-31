#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the video memory budget reported to a process that shares the segment."""
import argparse
import pathlib
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument('--root', required=True)
parser.add_argument('--cc', required=True)
args = parser.parse_args()
root = pathlib.Path(args.root) / 'drivers/directx/dxgkrnl'
core = (root / 'residency_core.c').read_text()
header = (root / 'residency_core.h').read_text()
vidmm = (root / 'vidmm.c').read_text()

if '*Budget = DxgkResidencyCoreBudgetReport(' not in vidmm:
    raise RuntimeError('the budget query must report the shared budget')

fixture = r'''
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#define _In_
#define max(a, b) ((a) > (b) ? (a) : (b))
#define min(a, b) ((a) < (b) ? (a) : (b))
typedef unsigned ULONG;
typedef uint64_t ULONGLONG;
typedef unsigned char BOOLEAN;
''' + re.search(r'(?ms)^typedef struct _DXGK_RESIDENCY_BUDGET\n.*?^\}[^;]*;', header)[0] + '\n'
harness = r'''
int main(void)
{
    DXGK_RESIDENCY_BUDGET game = { .Budget = 192, .Maximum = 192, .Initialized = 1 };

    /* Alone, a process still sees the whole segment. */
    assert(DxgkResidencyCoreBudgetReport(&game, 0, 0) == 192);
    /* Memory other processes hold is not offered to this one. */
    assert(DxgkResidencyCoreBudgetReport(&game, 40, 2) == 152);
    /* Never less than an equal share, also when shared placements count twice. */
    assert(DxgkResidencyCoreBudgetReport(&game, 180, 1) == 96);
    assert(DxgkResidencyCoreBudgetReport(&game, UINT64_MAX, 2) == 64);
    assert(DxgkResidencyCoreBudgetReport(&game, 192, UINT32_MAX) == 0);
    /* The reservation is guaranteed, and a lowered budget is a ceiling. */
    game.Reservation = 128;
    assert(DxgkResidencyCoreBudgetReport(&game, 180, 1) == 128);
    game.Budget = 100;
    assert(DxgkResidencyCoreBudgetReport(&game, 0, 0) == 100);
    game.Initialized = 0;
    assert(DxgkResidencyCoreBudgetReport(&game, 0, 0) == 0);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    test = pathlib.Path(directory) / 'test.c'
    binary = test.with_suffix('')
    function = re.search(r'(?ms)^ULONGLONG\nDxgkResidencyCoreBudgetReport\(.*?^\}\n', core)[0]
    test.write_text(fixture + function + harness)
    subprocess.run([args.cc, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-o', str(binary), str(test)], check=True)
    subprocess.run([str(binary)], check=True)
