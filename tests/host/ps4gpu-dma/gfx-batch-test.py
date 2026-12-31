#!/usr/bin/env python3
# PROJECT:     PS4OpenNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Run the batching of WDDM draws over a scripted GFX ring
# COPYRIGHT:   Copyright 2026 PS4OpenNT contributors

import argparse
from pathlib import Path
import re
import subprocess
import tempfile

parser = argparse.ArgumentParser()
parser.add_argument("--root", required=True, type=Path)
parser.add_argument("--cc", required=True)
args = parser.parse_args()
driver = args.root / "drivers/directx/ps4gpu"
dma = (driver / "ps4_wddm_dma.c").read_text()
dma_header = (driver / "ps4_wddm_dma.h").read_text()
gfx = (driver / "ps4_gfx7.c").read_text()
gfx_header = (driver / "ps4_gfx7.h").read_text()
gfx3d_header = (driver / "ps4_gfx3d.h").read_text()
state_core = (driver / "ps4_wddm_state_core.h").read_text()


def find(pattern, source):
    match = re.search(pattern, source, re.MULTILINE | re.DOTALL)
    if not match:
        raise RuntimeError(f"Could not extract {pattern}")
    return match.group()


def struct(name, source):
    return find(rf"^typedef struct _{name}\n\{{.*?^\}} {name}[^;]*;$", source)


def function(name, source):
    return find(rf"^(?:static )?(?:__inline )?\w+\n{name}\([^;{{]*\)\n\{{.*?^\}}$", source)


types = "\n".join([
    find(r"^#define PS4_GFX7_MAX_BATCH_IBS .*?$", gfx_header), struct("PS4_GFX7_IB", gfx_header),
    struct("PS4_GFX3D_TARGET", gfx3d_header), struct("PS4_GFX3D_TARGETS", gfx3d_header),
    *re.findall(r"^#define PS4_WDDM_GFX_(?:BATCH|COPY)_\w+ .*$", dma_header, re.MULTILINE),
    struct("PS4_WDDM_GFX_BATCH", dma_header), struct("PS4_WDDM_ENGINE_WAIT", dma_header),
    find(r"^typedef enum _PS4_WDDM_ENGINE_WAIT_PLAN\n\{.*?^\} PS4_WDDM_ENGINE_WAIT_PLAN;$", state_core),
    find(r"^typedef enum _PS4_WDDM_STALL\n\{.*?^\} PS4_WDDM_STALL;$", dma_header), struct("PS4_WDDM_TIMES", dma_header),
    find(r"^#define PS4_WDDM_MAX_3D_SDMA_CMDS_PER_BATCH .*?$", dma)])
functions = "\n\n".join([
    function("Ps4WddmTranslateOptAddr", dma),
    function("Ps4WddmBufferCopyFitsGfx", dma), function("Ps4WddmRecordEngine", dma),
    function("Ps4WddmPlanEngineWait", state_core), function("Ps4WddmPrepareEngineLocked", dma),
    function("Ps4WddmTimesSubmittedLocked", dma), function("Ps4WddmCommitEngineWaitLocked", dma), function("Ps4WddmBeginSdmaBatchLocked", dma),
    function("Ps4WddmTryEmit3dSdmaRunLocked", dma),
    function("Ps4Gfx7SubmitIbsNonBlocking", gfx), function("Ps4WddmSubmitGfxBatchLocked", dma),
    function("Ps4WddmAppendGfxBatchLocked", dma), function("Ps4WddmTryEmit3dGfxRunLocked", dma),
    function("Ps4WddmTryEmitHwDma", dma)])

# PresentSourceWait sees a use of a frame only in Ps4WddmTranslateOptAddr, so the translation of
# a 3D record must not take any other way to an address.
translation = dma[dma.index("Ps4WddmSurfaceSpanBytes("):dma.index("Ps4WddmCopyDirectBo3dAddrs(")]
if re.search(r"TranslateSlabAddr|TranslateResourceAddr|SlabGart", translation):
    raise RuntimeError("A 3D record address does not go through Ps4WddmTranslateOptAddr")

fixture = Path(__file__).with_name("gfx-batch-test.c").read_text()
for marker, text in (("/* Driver types */", types), ("/* Driver functions */", functions)):
    if fixture.count(marker) != 1:
        raise RuntimeError(f"Missing or repeated {marker}")
    fixture = fixture.replace(marker, text)

with tempfile.TemporaryDirectory() as temp:
    source = Path(temp) / "gfx-batch.c"
    executable = source.with_suffix("")
    source.write_text(fixture)
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-Wno-format", "-I", str(args.root / "sdk/include"), "-I", str(driver), str(source), "-o", str(executable)],
                   check=True)
    subprocess.run([str(executable)], check=True)
