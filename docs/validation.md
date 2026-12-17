# Export validation

## Current offline GPU audit

Validation performed on 2026-12-17 against LiberNT pin
`1ade5009aa9b3f3d5735a828e712846a5befcaf9`.

- AMD64 Release built `ps4gpu`, `softgpu`, `ps4kmt`, `ps4d3d11` and `ps4ogl`.
- I386 Release with `WOW64_I386_PS4_D3D11=ON` built `ps4kmt` and
  `ps4d3d11.dll`.
- All 56 selected GPU/UMD/video tests passed or skipped as expected: firmware,
  H.264 reference input and the deferred-command-list hardware probe remain
  skipped. All 38 dxgkrnl host contracts passed.
- The complete 126-test host suite had 121 passes, 3 expected skips and the two
  unrelated pre-existing USB LeakSanitizer failures
  `usb.config_total_length` and `usb.hidusb_hid_descriptor`.
- Final AMD64 `ps4gpu.sys` SHA-256:
  `7790b07b57adc1043433278feea34eff05f494413d8b92082257100530d0922a`.
- Current pin intentionally has no buildable `softgpuum.dll`; DXVA2/D3D9 must
  not be claimed available from registration alone. D3D11 Video and the
  system MFT path use the built `ps4d3d11.dll`.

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
