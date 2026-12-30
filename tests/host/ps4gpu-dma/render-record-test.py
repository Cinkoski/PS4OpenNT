#!/usr/bin/env python3
# PROJECT:     PS4OpenNT host-native tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Capture, validation and patching of P43D records by the KMD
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

functions = (
    ("ps4_gfx3d.h", ("Ps4WddmIsMsaaSrv",)),
    ("ps4_gfx3d.c", (
        "Ps4WddmFillImgFormat", "Ps4WddmMapImgFormat", "Ps4Gfx3dFormatIsBlockCompressed", "Ps4Gfx3dFormatBytesPerPixel",
        "Ps4Gfx3dBcTiledSrvSpan", "Ps4WddmNativeMipsLayout", "Ps4Gfx3dNativeMipsSrvSpan",
        "Ps4Gfx3dStencilSrvSpan", "Ps4Gfx3dNativeMip2dSrvSpan",
        "Ps4Gfx3dExtSrvSpan")),
    ("platform_ps4gpu.c", (
        "Ps4Validate3dOpenAllocation", "Ps4BindingPatchIndex", "Ps4VbPatchIndex", "Ps4MrtPatchTarget", "Ps4IsCsCounterPatchSlot",
        "Ps4SeparateSrvPatchTarget", "Ps4IsValid3dPatchSlot", "Ps4SafeMulU64", "Ps4SafeAddU64",
        "Ps4SafeAlignUpU64", "Ps4Zero3dCmdAddresses", "Ps4MsaaSrvPatchSpan", "Ps4TessPatchSpan", "Ps4Compute3dPatchSpan",
        "Ps4CheckMsaaTargets", "Ps4MsaaSrvsQualified", "Ps4ImageFormatsQualified", "Ps4RecordImageFormatsQualified",
        "Ps4RenderP43d")),
)
body = []
gfx3d = (driver / "ps4_gfx3d.c").read_text()
body.extend(re.findall(r"^#define CIK_(?:SQ_SEL|IMG)_\w+ .*$", gfx3d, re.MULTILINE))
body.extend(re.findall(r"^#define PS4_WDDM_RASTER_MAX_DIM .*$", gfx3d, re.MULTILINE))
body.append(re.search(r"^typedef struct _PS4_WDDM_IMG_FMT\n\{.*?^\} PS4_WDDM_IMG_FMT;$",
                      gfx3d, re.MULTILINE | re.DOTALL).group())
for filename, names in functions:
    source = (driver / filename).read_text()
    for name in names:
        match = re.search(rf"^{name}\([^;{{]*\)\n\{{.*?^\}}$", source, re.MULTILINE | re.DOTALL)
        if not match:
            raise RuntimeError(f"Could not extract {name} from {filename}")
        start = source.rfind("\n", 0, match.start() - 1) + 1
        line = source.count("\n", 0, start) + 1
        body.append(f'#line {line} "{filename}"\n{source[start:match.end()]}')

fixture = Path(__file__).with_name("render-record-test.c").read_text()
marker = "/* KMD implementation */"
if fixture.count(marker) != 1:
    raise RuntimeError("Missing or repeated implementation marker in test fixture")
with tempfile.TemporaryDirectory() as temp:
    generated = Path(temp) / "render-record.c"
    executable = generated.with_suffix("")
    generated.write_text(fixture.replace(
        marker, "\n\n".join(body) + '\n#line 1 "render-record-test.c (cases)"', 1))
    subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                    "-Wno-unused-parameter", "-I", str(args.root / "sdk/include"),
                    str(generated), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
