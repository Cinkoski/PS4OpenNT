# GPU status

## Implemented

- Liverpool/Gladius PCI discovery, GMC7/GART, VRAM reporting, SDMA, command processors, GFX7, interrupt handling and DCE8 display ownership.
- WDDM miniport, user-mode `ps4kmt`, D3D11 runtime/GCN compiler, OpenGL/GLSL compiler, DXVA2/UVD integration, MSAA, predication, synchronization and test probes.
- Host tests cover packet ordering, shader lowering, GART/MDL behavior, DMA retirement, firmware validation and memory-copy semantics.

## Works

- Console evidence exists for GPU bring-up, SDMA/GFX self-tests, direct 1080p scanout, D3D/OpenGL paths, hardware UVD exposure and many API/MSAA probes.
- Private VRAM residency, eviction and byte-preserving restoration have passed selected CUH-2216A qualification runs.

## Does not work or is unqualified

- Repeated Chrome/Steam composition can still reject presentation batches and restart GPU processes.
- Residency reclamation can exceed application timing expectations; SDMA-isolated recovery is not a released default.
- AMD/Gladius variants, all API feature combinations and current uncommitted working-tree changes require fresh qualification.
- External CP/RLC/SDMA/MEC/UVD firmware is not included.

## Evidence

See `docs/libernt-known-issues.md`, `docs/plans/graphics-apis.md`, `docs/plans/gpu-memory-residency.md`, and `tests/host/`.

