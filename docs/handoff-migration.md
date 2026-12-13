# Handoff migration

The prior root, archived and stub handoff files are not copied into this repository. Their actionable information is split as follows:

| Former handoff topic | New location |
| --- | --- |
| Overall repository contents and source layout | `README.md`, `docs/status-overview.md` |
| Driver implementation and console status | Each driver's `STATUS.md` |
| Remaining work and acceptance | Each driver's `PLAN.md`, `docs/plans/` |
| LiberNT modifications, build and image integration | `docs/libernt-ps4-integration.md` |
| Confirmed and suspected LiberNT defects | `docs/libernt-known-issues.md` |
| Graphics, D3D/OpenGL, DWM and presentation | `docs/plans/graphics-apis.md` |
| VRAM, VidMm and GPUVA residency | `docs/plans/gpu-memory-residency.md` |
| DXVA/UVD video decode | `docs/plans/video-decode.md` |
| Stub, PCI, display, sleep and warmboot | `docs/plans/boot-power.md` |
| Host, emulator and LAN procedures | `docs/testing/host.md`, `emulator.md`, `hardware.md` |
| Deployment, trust catalog and rollback | `docs/testing/hardware.md`, `docs/libernt-ps4-integration.md` |

Transient measurements, personal paths, local IPs, SSD identities, serial logs, raw dumps and superseded binary hashes are intentionally omitted. A new qualification must record equivalent evidence next to the exact source-built candidate instead of extending an unbounded handoff.

