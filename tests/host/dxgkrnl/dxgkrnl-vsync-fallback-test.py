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

source = (args.root / "drivers/directx/dxgkrnl/display.c").read_text()
helper = re.search(
    r"^static BOOLEAN\nDxgkpPresentTimerNeedsSyntheticVblank\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not helper:
    raise RuntimeError("Missing present timer fallback helper")

timer_dpc = re.search(
    r"^static VOID\nNTAPI\nDxgkpPresentTimerDpc\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not timer_dpc:
    raise RuntimeError("Missing present timer DPC")
if "DxgkpPresentTimerNeedsSyntheticVblank(" not in timer_dpc.group():
    raise RuntimeError("Present timer DPC does not use the stale-queue fallback")
if "DxgkpNotifyVSync(" not in timer_dpc.group():
    raise RuntimeError("Present timer DPC does not deliver synthetic VSync")

timer_start = re.search(
    r"^VOID\nDxgkpStartPresentTimer\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
if not timer_start:
    raise RuntimeError("Missing present timer startup")
if "IsDisplayOnlyDriver" in timer_start.group():
    raise RuntimeError("Present timer startup is still display-only")

fixture = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#define BOOLEAN int
#define ULONG uint32_t
#define LONG64 int64_t
#define ULONGLONG uint64_t
#define MAXULONGLONG UINT64_MAX
#define TRUE true
#define FALSE false
#define _In_
""" + helper.group() + r"""
int main(void)
{
    const LONG64 frequency = 1000000;
    assert(!DxgkpPresentTimerNeedsSyntheticVblank(FALSE, 25000, 0, frequency, 25));
    assert(DxgkpPresentTimerNeedsSyntheticVblank(TRUE, 25000, 0, frequency, 25));
    assert(!DxgkpPresentTimerNeedsSyntheticVblank(TRUE, 25000, 5000, frequency, 25));
    assert(DxgkpPresentTimerNeedsSyntheticVblank(TRUE, 30000, 5000, frequency, 25));
    assert(DxgkpPresentTimerNeedsSyntheticVblank(TRUE, 1000, 2000, frequency, 25));
    assert(DxgkpPresentTimerNeedsSyntheticVblank(
               TRUE, INT64_MAX, 0, frequency, 25));
    assert(!DxgkpPresentTimerNeedsSyntheticVblank(
               TRUE, 25000, 5000, 0, 25));
    assert(!DxgkpPresentTimerNeedsSyntheticVblank(
               TRUE, 25000, 5000, frequency, 0));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "vsync-fallback.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
