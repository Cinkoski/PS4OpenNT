# Graphics API plan

## Scope

Complete qualification of D3D9/10/11, OpenGL, DWM presentation, MSAA, predication, synchronization, shader lowering, and the WineD3D/D3D11 integration. DirectX 12 is deferred.

## Work

1. Reproduce Chrome and Steam presentation failures with the exact runtime, UMD and miniport hashes.
2. Separate `Present1`, D3DKMT render, residency and DWM composition timing in the trace.
3. Finish GPU-predicated operations and conditional copy/update paths only where miniport capability and host tests agree.
4. Maintain the existing bit-exact DXBC/GLSL-to-GCN host test corpus for every compiler edit.
5. Exercise AMD64 and WoW64 D3D11 independently; do not count one architecture for the other.
6. Re-run basic raster, texture, MSAA, query, stream output and swapchain cases after each presentation change.

## Acceptance

No rejected `Present1` in the agreed sustained Chrome/Steam test, no GPU-process restart, valid output pixels, bounded DWM frame gaps, and identical host-test results for the shader/compiler changes.

