# Export validation

## Current offline GPU audit

Validation performed on 2026-12-17 against LiberNT pin
`1ade5009aa9b3f3d5735a828e712846a5befcaf9`.

- AMD64 Release built `ps4gpu`, `ps4d3d9`, `ps4d3d11`, `ps4ogl`, `ps4mft`,
  `ps4kmt`, SoftGPU, DXGKRNL and the final `LiberNT.img`.
- I386 Release built PE32 `ps4d3d9.dll`, `ps4d3d11.dll`, `ps4ogl.dll` and
  `ps4mft.dll`.
- The freshly prepared release host command selected 115 tests: 113 passed and
  two were skipped as expected (external firmware validation and H.264
  reference input). The broader
  139-test run had 135 passes, the same two expected skips and two unrelated
  pre-existing USB LeakSanitizer failures.
- The final AMD64 image contains the KMD/UMD/ICD/MFT set in `Windows\system32`,
  all four client DLLs in `SysWOW64`, and `ps4gpu.inf` with native/WoW64 MFT
  COM and Media Foundation registrations.
- Final `LiberNT.img`: 1,610,612,736 bytes, SHA-256
  `0bb901381d79a850dca9d013a92c1f010bbb8d7e6e465a0dd7cde307dcda3659`.
- Final module SHA-256 values:
  - `ps4gpu.sys`: `4346806a72a9db04b11a251c13f28694d987924f64e94815c7e3b3560874b5f7`
  - AMD64 `ps4d3d9.dll`: `c0390cc02cd83f716badd50de8efeb730d2b2d54cba44ccafb5f2e160a38fc09`
  - AMD64 `ps4d3d11.dll`: `92808e6cdef2120f4ada5aecf74d8d68e937659ebe25a7d51b6342e090b86ed7`
  - AMD64 `ps4ogl.dll`: `9d91b263ec2b1d0ca696facbe5d0ff6243c300adb655526eff08c885b00d964a`
  - AMD64 `ps4mft.dll`: `2e154a65ecd065616d902cd8eb55478bb994b05495aae26e80ed59df5f5781ee`
  - I386 `ps4d3d9.dll`: `498b7408aa9aa936bb4a1a08518e7befa6c3c18cf714448c39d7097ca6906767`
  - I386 `ps4d3d11.dll`: `743f9cce9194189604a22360b186aa8f6eaef831bc2b939145b03cf8452d38c1`
  - I386 `ps4ogl.dll`: `406d8a578d68803473f2cdcd4042c988bc508e4acfc0e617f54719965fb2b077`
  - I386 `ps4mft.dll`: `ecece12a9b8656e352b9d9eb1da17e0cb19f2b202cc197977d3f728cde27a983`
- Verified package manifests for 9923 and 9924:
  `1944442a6a07835ab17845721d782b867a36b1bb3b54d13e3936c0017eb43320` and
  `3c9d682bdf5380a4014ccc693bf9bcd32bfda6fc6d02d01ab02bfc6fa223c73a`.
  These are artifact-only manifests: no external firmware file was available,
  so the `firmware` array is empty and deployment remains gated on separately
  supplied, legally cleared and pinned UVD/VCE firmware.

No PS4 reboot, active driver replacement, or SSD deployment was performed by
this offline pass.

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
