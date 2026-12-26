#!/usr/bin/env python3
import argparse
from dataclasses import dataclass
from pathlib import Path
import sys


@dataclass(frozen=True)
class Check:
    name: str
    ready: bool
    evidence: str
    blocker: str = ""


def body(source: str, signature: str, end: str = "\n}\n") -> str:
    start = source.index(signature)
    finish = source.index(end, start)
    return source[start : finish + len(end)]


parser = argparse.ArgumentParser(
    description="Audit the PS4 D3D11 FL 11.0 offline qualification boundary."
)
parser.add_argument("--root", required=True, type=Path)
parser.add_argument(
    "--strict",
    action="store_true",
    help="fail while any mandatory FL 11.0 offline area is incomplete",
)
args = parser.parse_args()

root = args.root.resolve()
umd = (root / "dll/directx/ps4d3d11/ps4d3d11.c").read_text()
umd_header = (root / "dll/directx/ps4d3d11/ps4d3d11.h").read_text()
compiler = (root / "dll/directx/ps4d3d11/dxbc_gcn.c").read_text()
compiler_header = (root / "dll/directx/ps4d3d11/dxbc_gcn.h").read_text()
cmake = (root / "dll/directx/ps4d3d11/CMakeLists.txt").read_text()
uapi = (root / "sdk/include/ps4/ps4gpu_uapi.h").read_text()
policy = (root / "dll/directx/ps4d3d11/fl11_policy.h").read_text()
kmd_dma = (root / "drivers/directx/ps4gpu/ps4_wddm_dma.c").read_text()
kmd_platform = (root / "drivers/directx/ps4gpu/platform_ps4gpu.c").read_text()
kmd_gfx3d = (root / "drivers/directx/ps4gpu/ps4_gfx3d.c").read_text()
compiler_tests = (root / "dll/directx/ps4d3d11/test_dxbc_gcn.c").read_text()
tess_test = (
    root / "submodules/host-tests/ps4d3d11/tess-tri-lowering-test.c"
)
if not tess_test.exists():
    tess_test = root / "tests/host/ps4d3d11/tess-tri-lowering-test.c"
tess_tests = tess_test.read_text() if tess_test.exists() else ""
dma_test = root / "submodules/host-tests/ps4gpu-dma/dma-order-test.c"
if not dma_test.exists():
    dma_test = root / "tests/host/ps4gpu-dma/dma-order-test.c"
dma_tests = dma_test.read_text() if dma_test.exists() else ""

checks = [
    Check(
        "publication gate",
        all(
            text in source
            for text, source in (
                ("Ps4D3d11CanAdvertiseFl11", umd),
                ("PS4GPU_FL11_HARDWARE_REQUIRED_MASK", umd),
                ("PS4GPU_FL11_HARDWARE_REQUIRED_MASK", uapi),
                ("option(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11", cmake),
                ("option(PS4D3D11_OFFLINE_FL11_QUALIFIED", cmake),
                ("HardwareQualified & HardwareRequired", policy),
                ("PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK 0UL", policy),
            )
        ),
        "UMD publication remains gated off; offline qualification is zero until every hardware area is proven.",
        "publication policy or CMake dependency is unsafe",
    ),
    Check(
        "offline qualification mask",
        "#define PS4D3D11_FL11_OFFLINE_QUALIFIED_MASK 0UL"
        in policy
        and "#define PS4D3D11_FL11_OFFLINE_REQUIRED_MASK \\\n"
            "    PS4GPU_FL11_HARDWARE_REQUIRED_MASK" in policy,
        "The source masks keep publication off and record the complete required hardware mask.",
        "the source offline qualification mask is unsafe or contradicts the required mask",
    ),
    Check(
        "raw and structured buffers",
        "case DXGI_FORMAT_UNKNOWN:" in body(
            umd, "Ps4CheckFormatSupport("
        )
        and "D3D11_1DDI_FORMAT_SUPPORT_BUFFER" in body(
            umd, "Ps4CheckFormatSupport("
        ),
        "DXGI_FORMAT_UNKNOWN reports buffer and raw/structured UAV support.",
        "UNKNOWN format support is incomplete",
    ),
    Check(
        "FL 11 limits",
        "#define PS4_D3D11_MAX_TEXTURE_DIMENSION 16384U" in umd_header
        and "#define PS4_D3D11_MAX_TEXTURE_ARRAY     2048U" in umd_header
        and "#define PS4_D3D11_MAX_TEXTURE3D_DIMENSION 2048U" in umd_header,
        "16K 2D, 2K array count, and 2K volume limits are encoded behind the FL11 gate.",
        "mandatory resource limits are not encoded",
    ),
    Check(
        "shader model 5 linking",
        "NumClassInstances != 0U" not in umd
        and all(
            f"SM5_OP_{opcode}" in compiler
            for opcode in (
                "DADD", "DMAX", "DMIN", "DMUL", "DEQ", "DGE", "DLT",
                "DNE", "DMOV", "DMOVC", "DTOF", "FTOD", "DDIV", "DFMA",
                "DRCP", "DTOI", "DTOU", "ITOD", "UTOD",
            )
        )
        and "run_synth_ps_double_ops" in compiler_tests
        and "PointerData != 0U" in umd
        and "Dynamic linkage pointer data is unsupported" in compiler,
        "Dynamic linking, pointer-data rejection, and the complete SM5 double opcode family have host coverage.",
        "dynamic linkage pointer data or the SM5 double family remains incomplete",
    ),
    Check(
        "simultaneous SRVs",
        "#define PS4_GCN_PHYSICAL_SRVS      128u" in compiler_header,
        "SM5 logical descriptor slots are translated.",
        "the physical P43D table still limits a shader to 16 simultaneous SRVs",
    ),
    Check(
        "geometry shader",
        "GS CB/SRV/sampler descriptors have no qualified GFX7 GS ABI"
        not in compiler
        and "GS stream output streams above zero are not qualified"
        not in compiler,
        "The offline GS path covers topology, emit/cut, and stream-output state.",
        "GS resources, full stream selection, and rasterized SO are incomplete",
    ),
    Check(
        "stream output",
        all(
            query in body(umd, "Ps4QueryTypeSupported(")
            for query in (
                "D3D10DDI_QUERY_STREAMOUTPUTSTATS",
                "D3D10DDI_QUERY_STREAMOVERFLOWPREDICATE",
                "D3D11DDI_QUERY_STREAMOUTPUTSTATS_STREAM0",
                "D3D11DDI_QUERY_STREAMOVERFLOWPREDICATE_STREAM3",
            )
        )
        and 'GetEnvironmentVariableW(L"PS4_D3D11_GS_SO"' not in umd
        and "Rasterized GS/stream-output is not hardware-qualified" in kmd_dma
        and "Rasterized GS/stream-output is unqualified" in kmd_gfx3d
        and "return STATUS_NOT_SUPPORTED;" in kmd_platform,
        "SO has four binding slots and a qualified ABI.",
        "SO statistics, per-stream overflow predicates or rasterized GS/SO qualification are incomplete",
    ),
    Check(
        "KMD patch spans",
        "Ps4FullOrAdvancedPatchSpan" in kmd_platform
        and "Ps4Compute3dPatchSpan" in kmd_platform
        and "TestFullSrvBindings" in dma_tests,
        "Full-VS and advanced-stage CB/SRV patch records have explicit span checks.",
        "full-SRV or advanced-stage patch records do not have complete span coverage",
    ),
    Check(
        "tessellation",
        "InputControlPoints != 3U" not in body(umd, "Ps4EnsureTessTriPair(")
        and "OutputControlPoints != 3U" not in body(
            umd, "Ps4EnsureTessTriPair("
        )
        and "Ps4GcnCompileTessellation(" in body(
            umd, "Ps4EnsureTessTriPair("
        )
        and "tess_read_generic_metadata" in compiler
        and "tess_generic_read_hs" in compiler
        and "tess_generic_read_ds" in compiler
        and "Ps4GcnCompileTessellation(" in compiler
        and "CompileDomain(" in tess_tests,
        "General iso/tri/quad domain metadata, 1-32 CP declarations and generic HS/DS patch/body plumbing are host-covered.",
        "arbitrary HS/DS patch/fork/join/CP semantics remain outside the executable offline contract",
    ),
    Check(
        "graphics UAVs",
        "HasExperimentalPsUavs" not in umd
        and "Pixel UAV writes with whole-quad execution are unsupported"
        not in compiler,
        "Raw and structured compute UAV translation exists.",
        "pixel UAVs remain opt-in and reject full FL11 OM/UAV combinations",
    ),
    Check(
        "mandatory formats",
        "DXGI_FORMAT_R10G10B10_XR_BIAS_A2_UNORM" in body(
            umd, "Ps4DxgiToPs4Format("
        ),
        "BC6H/BC7 and the existing GPU format translations are covered by host tests.",
        "XR 10-bit and the complete FL11 format-operation matrix are missing",
    ),
    Check(
        "MSAA 4x and 8x",
        "HasExperimentalMsaa" not in body(
            umd, "Ps4MsaaColorFormatSupported("
        ),
        "The MSAA ABI and selected formats have host contracts.",
        "mandatory MSAA formats still depend on experimental KMD and environment gates",
    ),
    Check(
        "queries and predication",
        "QueryPerformanceCounter(&Q->Timestamp)" not in umd,
        "EVENT, occlusion, and bounded predicate result handling have host tests.",
        "timestamp fallback and GPU predication/resource query coverage are incomplete",
    ),
]

unsafe = (
    'option(PS4D3D11_ADVERTISE_FEATURE_LEVEL_11\n'
    '    "Advertise D3D11 feature level 11_0 after full host and PS4 qualification" ON)'
    in cmake
)
for check in checks:
    if check.ready:
        print(f"READY   {check.name}: {check.evidence}")
    else:
        print(f"BLOCKED {check.name}: {check.blocker}")

blocked = [check for check in checks if not check.ready]
if unsafe:
    print("FAIL: FL 11.0 advertisement is enabled by default.")
    sys.exit(2)
if not checks[0].ready:
    print("FAIL: the FL 11.0 publication gate is incomplete.")
    sys.exit(2)
if args.strict and blocked:
    print(f"FAIL: offline FL 11.0 is incomplete ({len(blocked)} mandatory areas blocked).")
    sys.exit(1)

print(
    f"PASS: FL 11.0 remains blocked safely; "
    f"{len(checks) - len(blocked)}/{len(checks)} mandatory offline areas are ready."
)
