#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later
# PURPOSE:     Adapterless Wine present-rect escapes remain narrowly recognized

import argparse
from pathlib import Path
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
header = (
    args.root.resolve()
    / "drivers/directx/dxgkrnl/escape_core.h"
).read_text().replace("#pragma once\n", "", 1)

fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
"""
fixture += header
fixture += r"""
int main(void)
{
    assert(DxgkEscapeCoreIsWinePresentRect(
        0, 0, 0x1234, 0x80000001UL, 1, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        1, 0, 0x1234, 0x80000001UL, 1, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        0, 1, 0x1234, 0x80000001UL, 1, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        0, 0, 0, 0x80000001UL, 1, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        0, 0, 0x1234, 7, 1, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        0, 0, 0x1234, 0x80000001UL, 0, sizeof(int) * 4, sizeof(int) * 4));
    assert(!DxgkEscapeCoreIsWinePresentRect(
        0, 0, 0x1234, 0x80000001UL, 1, sizeof(int), sizeof(int) * 4));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    source = Path(directory) / "escape.c"
    binary = Path(directory) / "escape"
    source.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
