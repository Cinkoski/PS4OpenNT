# Export validation

## Current offline GPU audit

Validation performed on 2026-12-17 against LiberNT pin
`1ade5009aa9b3f3d5735a828e712846a5befcaf9` with the USBPORT and D3D9 fixes
from `3e7f90509fda7f4542e5e3d5aaf58a8819122fae` and
`06e730b469014cc685e2b3940a6bb6da76877003`.

- AMD64 Release built `ps4gpu`, `ps4d3d9`, `ps4d3d11`, `ps4ogl`, `ps4mft`,
  `ps4kmt`, SoftGPU, DXGKRNL and the final `LiberNT.img`.
- I386 Release built PE32 `ps4d3d9.dll`, `ps4d3d11.dll`, `ps4ogl.dll` and
  `ps4mft.dll`.
- The freshly prepared release host command selected 116 tests: 114 passed and
  two were skipped as expected (external firmware validation and H.264
  reference input).
- The final AMD64 image contains the KMD/UMD/ICD/MFT set in `Windows\system32`,
  all four client DLLs in `SysWOW64`, and `ps4gpu.inf` with native/WoW64 MFT
  COM and Media Foundation registrations.
- Final `LiberNT.img`: 1,610,612,736 bytes, SHA-256
  `0b8682dc0d92dca86261c7be091cf665ee51361653aadbf1dcb02bda97765add`.
- Final module SHA-256 values:
  - AMD64 `usbport.sys`: `10318f060458351f41e0a5e11da43b5248cd453f6022d960c7dfaf8416d13653`
  - `ps4gpu.sys`: `2c879b745771f59befc0c660c589e253c9cf26bf5bb5abb2c3433bfa992321bc`
  - AMD64 `ps4d3d9.dll`: `c527b5b84b97a0f9bd69a78db45c3bce0b990d574d04ee33210fa26971ea54d4`
  - AMD64 `ps4d3d11.dll`: `61ee0c6d8110762bfecfcf93a3505bc39ec6960901578703855b8fab1b32c8b4`
  - AMD64 `ps4ogl.dll`: `2431bbb3d09f0ae63d0f01fce2ddf2be0f9f07cb12e3f1b941db6d7367e48a7a`
  - AMD64 `ps4mft.dll`: `3795a6625bb3aff5be610616da5efe184156dfc6df5e53587cb120d2f0da8759`
  - I386 `ps4d3d9.dll`: `d1d3b119770d3fc23d4af8fea73ddf5d6daefcc15d8f582daaeb5be6e09b36a5`
  - I386 `ps4d3d11.dll`: `e427446fdd440ca64f72c877389438b3e6a78a65aaceda17c8998254672aa472`
  - I386 `ps4ogl.dll`: `fa2a4405b7b14f5a4a0fb7c9d7964950425e0f90c92f323651a2d38617f69acc`
  - I386 `ps4mft.dll`: `3de92724ae1c14ad1acd2695d91dbbb7a2a6c41a88d21154d6dbc54b1c63504f`
- Verified package manifests for 9923 and 9924:
  `64ecb2005bcbc95130a63376498abc8a7a4dfc072ccde4d58abfbe0179b7c0ef` and
  `c178043d679fb13334a1ae74fa1592f951c098e3003104a7c43664d23b5fc4f5`.
  These are artifact-only manifests: no external firmware file was available,
  so the `firmware` array is empty and deployment remains gated on separately
  supplied, legally cleared and pinned UVD/VCE firmware.

The offline SSD received the new AMD64 `usbport.sys` and native/WoW64
`ps4d3d9.dll` files with read-back SHA-256 verification, then was synced and
safely unmounted. The existing `ps4gpu.sys`
(`4346806a72a9db04b11a251c13f28694d987924f64e94815c7e3b3560874b5f7`) was
preserved. Physical cold-boot, D3D9 clear/draw readback and final S5/restart
validation remain pending.

Validation performed on 2026-12-13 against a disposable LiberNT checkout at `91c7e6b878e3b7ee6f662af0395003d0da617428`.

## Build

- Driver-only build completed with all selected PS4 kernel and user-mode targets.
- Full AMD64 Release `LiberNT.img` completed: 1,610,612,736 bytes, SHA-256 `ce9c0d93661a17a49951cb255528b993d7f3f1f98ce193dc0e8d03819a43ea36`.
- The generated NTFS image contains `ps4gpu.sys`, `mt7668.sys`, `btmtksdio.sys`, `ps4gbe.sys`, `ps4icc.sys`, `ps4d3d11.dll`, `ps4ogl.dll`, and `ps4ctl.exe`; the WoW64 `ps4d3d11.dll` is also present.
- The full build uses LiberNT's packaged Mesa payload rather than requiring a separately built Windows static LLVM installation.

## Boot stub

- 14/14 host unit tests passed under UBSan.
- `stub.bin` built with 222,448 bytes, below the 262,144-byte limit.
- SHA-256: `722687473ecef54921c368d19f1a3fd4707a6b695a24b2293ec5f70c83a87bd0`.
- GCC warning pass completed without warnings.

## Extracted tests

- 56 scoped native host tests selected for PS4 GPU, D3D, OpenGL, DXVA, WDDM, USB and StorAHCI passed with 3 expected skips: external firmware, H.264 reference input, and the not-yet-present deferred-context hardware pixel probe.
- 36 Python LAN/deployment tool tests passed.
- Go LAN service tests passed with Go 1.26.

Generated build directories are disposable and are not part of the source repository. No console deployment or reboot was performed.
