# Export validation

## PS4 Slim shared-resource and UI validation — 2026-12-20

The live console now boots `dxgkrnl.sys`
`8fa4169975f21ab2cf493908dea60c6f03b1dfe46ca25f33186a48781edb0256` and
`win32k.sys`
`f4494b290e1930c0a394dd4a44189e4eb7210ae1b714e2c6ecb6ca7c0484b923` from
their default system paths. The service `ImagePath` values were restored after
candidate testing.

- Shared bundles: regular NT-handle and keyed/synchronization NT-handle
  `CreateSharedHandle` / `OpenSharedResource1` probes all returned `S_OK`.
  Chrome no longer entered its shared-image GPU crash loop, and Firefox stopped
  spending its startup profile in the same fallback/retry path.
- Win32k: DWM redirection buffers stay in cacheable system sections and publish
  by exchanging completed views. Brush objects use the existing GDI lookaside,
  solid brushes keep their attribute in-kernel, and transient menu/frame/snap
  drawing uses the stock `DC_BRUSH` instead of allocating and deleting brushes.
- Live smoke: cursor movement reached 61–94 us p95 in the 300-frame UI probes;
  the final six-move, two-submenu smoke had no blank, settle or selection
  failures. GPU state reported no faults, TDRs, invalidation overflows or
  pending frames. The synthetic probe's full-dirty paint p95 remains about
  37–40 ms because that program deliberately creates a new solid brush on
  every frame; the menu path no longer uses that temporary-brush pattern.

## PS4 Slim hardware qualification — 2026-12-18

The live candidate used LiberNT pin
`1ade5009aa9b3f3d5735a828e712846a5befcaf9` and was activated on PS4 Slim
`1002:9923` as one KMD/UMD pair. The loaded files were:

| File | SHA-256 |
| --- | --- |
| `System32\drivers\ps4gpu.sys` | `a45e9059c3aba9262430edf7149805c8efe6faa8c1e989d402e930824f7a3f8a` |
| AMD64 `System32\ps4d3d9.dll` | `5a83bf836fe5659d71d1586f1ded02ff61954169ef1b13883eab4cfc1a02c281` |
| i386 `SysWOW64\ps4d3d9.dll` | `6524d994520486bfe55eca452cfb8921572d51191acff505dde0f688c1aae90e` |

- Host: 116 selected tests passed (two expected firmware/H.264-reference skips).
  Fresh Release builds produced the paired KMD, AMD64 UMD and PE32 UMD.
- TDR/presentation: ten consecutive mixed GL/GDI runs completed 54/54 pixels
  with no TDR, `SubmitIbNonBlocking` error or post-reset IOCTL. Three VBlank
  runs reported 120/120 blank and 120/120 near-edge samples at 59.862 Hz.
  Damage was 39/39; blur, blur cache and overlap passed. The latest UMD pair
  was activated by warmboot. After one transient boot-menu stop on the first
  activation attempt, a console start and the subsequent controlled warmboot
  both restored SSH. The live KMD/AMD64/PE32 hashes matched each build,
  `gpu-log` stayed clean, and the post-warmboot timed GL/GDI run completed
  54/54 without a TDR.
- D3D9: native AMD64 and WoW64 processes loaded the System32/SysWOW64 modules,
  drew the same 128×128 triangle and returned `ff423f7e` from readback.
  `createflags` was 56/56, `exmodes` 11/11 and `presentparams` 19/19 on both
  architectures. Those API selectors and readback were repeated after the
  latest UMD hashes above became active. Scoped D3D9Ex QI, display-mode
  validation, D24S8, user-memory texture/surface, L8 and subrectangle lock
  paths passed; this is not full conformance for reset, device-loss/occlusion,
  alpha test, all shader tokens, additional swapchains or fullscreen Ex.
- D3D10/11: the native and WoW64 system paths reported FL 10.1, rendered
  `0xff00ff00`, completed the fence and shared-resource probes, and passed the
  selected AMD64/WoW64 D3D11/DXGI core matrix. The 133-selector DXGI matrix had
  six nonzero selectors: composition-damage/DWM, query ordering, shader-LOD
  compile, and the software adapter; feature-gated or skipped tests do not
  qualify FL 11, compute, MSAA or video caps.
- Memory: the 192 MiB RAM/GART segment placed and restored a 3 MiB allocation
  with full byte comparison and no GART `failed_fits`. The console has no
  dedicated VidMm VRAM segment in this candidate, so VRAM pressure, local
  eviction and VRAM recovery remain unqualified.
- Video: `ps4mft.dll` registered the decoder/encoder MFT classes AMD64/WoW64
  (the encoder was removed later, see [vce.md](../ps4-gpu/vce.md)),
  but `ps4videocaps` still reported zero codecs/formats and the registry did not
  assert legal consent or hardware qualification. UVD/VCE publication and
  current decode/encode hardware tests remain blocked on those explicit gates.
- Model scope: only PS4 Slim `9923` was physically available. PS4 Pro `9924`
  remains unqualified.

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
