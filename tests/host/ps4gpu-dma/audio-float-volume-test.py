#!/usr/bin/env python3
# PROJECT:     LiberNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Verify software endpoint volume handles IEEE-float PCM

import argparse
from pathlib import Path
import re
import subprocess
import tempfile


parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()

source = (
    args.root / "sdk/include/libernt/libs/sound/softwarevolume.h"
).read_text()
assert "FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE" in source
match = re.search(
    r"^static inline VOID\nLiberNTApplySoftwareVolume\(.*?^\}", source,
    re.MULTILINE | re.DOTALL,
)
if not match:
    raise RuntimeError("could not find LiberNTApplySoftwareVolume")

fixture = r'''
#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef int8_t BYTE;
typedef int8_t BOOL;
typedef int16_t SHORT;
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef uint16_t WORD;
typedef size_t SIZE_T;
typedef void VOID;
typedef unsigned char BOOLEAN;
#define FALSE 0
#define TRUE 1
#define RtlCopyMemory(destination, source, size) memcpy(destination, source, size)
#define LIBERNT_SOFTWARE_VOLUME_MIN (-96L * 65536)

typedef struct
{
    LONG Level[2];
    ULONG Muted;
} LIBERNT_SOFTWARE_VOLUME;

/* IMPLEMENTATION */

int main(void)
{
    LIBERNT_SOFTWARE_VOLUME state = {{-20L * 65536, 0}, 0};
    SHORT integer[] = {10000, -10000};
    float floating[] = {1.0f, -1.0f, -0.5f, 0.5f};

    LiberNTApplySoftwareVolume(&state, (BYTE *)integer, 1, 2, 16, 16, FALSE);
    assert(integer[0] == 1000 && integer[1] == -10000);

    LiberNTApplySoftwareVolume(&state, (BYTE *)floating, 2, 2, 32, 32, TRUE);
    assert(fabsf(floating[0] - 0.1f) < 0.0001f);
    assert(floating[1] == -1.0f);
    assert(fabsf(floating[2] + 0.05f) < 0.0001f);
    assert(floating[3] == 0.5f);

    state.Muted = 1;
    LiberNTApplySoftwareVolume(&state, (BYTE *)floating, 2, 2, 32, 32, TRUE);
    assert(floating[0] == 0.0f && floating[1] == 0.0f &&
           floating[2] == 0.0f && floating[3] == 0.0f);
    return 0;
}
'''

with tempfile.TemporaryDirectory() as directory:
    source_path = Path(directory) / "audio-float-volume.c"
    binary_path = Path(directory) / "audio-float-volume"
    source_path.write_text(fixture.replace("/* IMPLEMENTATION */", match.group()))
    subprocess.run(
        [args.cc, "-std=c11", "-Wall", "-Wextra", "-Werror",
         str(source_path), "-lm", "-o", str(binary_path)],
        check=True,
    )
    subprocess.run([str(binary_path)], check=True)

print("PASS: software volume preserves IEEE-float PCM semantics")
