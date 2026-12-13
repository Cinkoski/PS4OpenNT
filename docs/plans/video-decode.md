# Video decode plan

## Goal

Provide a qualified H.264 decode path from DXVA2/D3D11 Video to the PS4 UVD block without embedding firmware in the repository.

## Work

1. Keep firmware loading, header validation and message construction independently testable.
2. Maintain synthetic IDR/reference fixtures for host testing.
3. Compare passive boot/register state with real hardware before firmware startup.
4. Qualify NV12/CbCr layout, stride, color conversion and AMD64 user-mode exposure.
5. Require complete command completion and valid decoded pixels, not only a created device or accepted submission.
6. Keep unsupported profiles and corrupt/mismatched firmware on a clean failure path.

## Acceptance

The selected 720p/1080p H.264 cases decode valid frames on hardware, host fixtures remain bit-stable, and no API reports success for an unexecuted or failed UVD command.

