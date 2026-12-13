# GPU plan

1. Freeze one coherent miniport, `dxgkrnl`/`dxgmms2`, UMD and runtime candidate.
2. Finish the SDMA-private recovery qualification and reject unsafe fencing/quiescence states.
3. Resolve Chrome/Steam `Present1` and residency-batch failures before extending API scope.
4. Keep D3D11/OpenGL compiler regressions bit-exact and add WoW64 qualification separately.
5. Finish video decode and display/audio integration without requiring embedded firmware.

Acceptance and investigation detail are in `docs/plans/graphics-apis.md`, `docs/plans/gpu-memory-residency.md`, and `docs/plans/video-decode.md`.

