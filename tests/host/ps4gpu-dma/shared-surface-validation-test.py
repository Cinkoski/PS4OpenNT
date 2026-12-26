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

source = (args.root / "sdk/lib/ps4kmt/ps4kmt.c").read_text()
validator = re.search(
    r"^static BOOLEAN\nPs4KmtValidateSharedSurfaceDimensions\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
present = re.search(
    r"^LONG\nPs4KmtPresentBoToSharedSurface\(.*?^\}",
    source,
    re.MULTILINE | re.DOTALL,
)
assert validator and present
assert "Ps4KmtValidateSharedSurfaceDimensions(Width, Height)" in present.group()
assert "(ULONGLONG)SrcPitchBytes < ((ULONGLONG)Width * 4ULL)" in present.group()

fixture = r"""
#include <assert.h>
#include <stdint.h>
#define _In_
#define BOOLEAN int
#define FALSE 0
#define TRUE 1
#define ULONG uint32_t
#define MAXLONG INT32_MAX
""" + validator.group() + r"""
int main(void)
{
    assert(Ps4KmtValidateSharedSurfaceDimensions(1, 1));
    assert(Ps4KmtValidateSharedSurfaceDimensions(0x3fffffffUL, 1));
    assert(!Ps4KmtValidateSharedSurfaceDimensions(0, 1));
    assert(!Ps4KmtValidateSharedSurfaceDimensions(1, 0));
    assert(!Ps4KmtValidateSharedSurfaceDimensions(0x40000000UL, 1));
    assert(!Ps4KmtValidateSharedSurfaceDimensions(1, 0x80000000UL));
    return 0;
}
"""

with tempfile.TemporaryDirectory() as directory:
    path = Path(directory) / "shared-surface-validation.c"
    binary = path.with_suffix("")
    path.write_text(fixture)
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(path), "-o", str(binary)],
        check=True,
    )
    subprocess.run([str(binary)], check=True)
