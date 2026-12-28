# Known LiberNT and integration issues

These entries distinguish a PS4-specific driver defect from a generic LiberNT limitation. A present log or successful initialization alone is not acceptance.

| Area | Status | Issue and expected behavior | Evidence boundary |
| --- | --- | --- | --- |
| NTFS metadata write-back | Mitigated | `ntfslib_new` holds metadata writes in memory and writes them back unordered and without a journal. A power cut, hang or reset during writes can leave folders where `mkdir` fails with error 1392. Shut down normally; reflash a damaged disk. | Reproduced only in a host model of the cache; not confirmed on a console. |
| D3D presentation | Open | Chrome/Steam workloads can reach `D3DKMTRender -> STATUS_DEVICE_BUSY` and then `Present1 -> 0x887A000A`, causing GPU-process exits. The expected result is sustained publication to DWM without rejected batches. | Reproduced on PS4 Slim with selected runtime/UMD pairs; exact affected build must accompany each result. |
| WDDM residency | Open | VRAM pressure can expose slow victim save/restore, residency pin failures and uneven animation. Eviction and restoration must preserve all bytes without unbounded stalls. | Host tests plus CUH-2216A pressure runs; final SDMA-isolated transfer path still needs qualification. |
| VidMm/GPUVA | Open | Some migration and GPUVA paths are hardware-dependent and can quarantine mappings or stop warmboot safely. Expected behavior is either complete transfer success or an explicit, recoverable refusal. | Hardware evidence exists for several builds; do not infer newer changes passed. |
| HDMI audio | Open | Audio can be audible while still having gaps. Volume endpoints and Core Audio activation must be checked separately from successful HDMI routing. | On CUH-2216A the VBIOS reports no spread spectrum, and a 2380 ppm correction of the audio DTO removed the gaps from a looped 1 kHz tone. That value is now the default; normal playback and other models are unverified. `AudioSpreadPpm` (REG_DWORD, 0-10000) under `Services\ps4gpu\Parameters` replaces the VBIOS value. Real endpoint and stream continuity acceptance remains incomplete. |
| System trust catalog | Deployment constraint | A kernel and cataloged system libraries must be replaced as one coherent set. `MicrosoftSignedOnly` must accept known files and reject an uncataloged control. | Catalog mismatch is an image integration failure, not proof of an unrelated kernel bug. |
| DirectX 12 / Win32k composition | Deferred | DX12 and green-border/composition investigations are not part of the base qualification. | No base acceptance claim. |
| Wi-Fi | Unverified end-to-end | Initialization and firmware loading are implemented; association, WPA2 and DHCP require fresh console evidence. | Earlier runs reached board/firmware stages but do not qualify the final source set. |
| Wi-Fi firmware | External dependency | The driver must fail cleanly without board/patch/RAM files and must not silently substitute stale or mismatched files. | Firmware is not included in this source export. |
| AHCI/internal disk | Safety limitation | The internal Orbis HDD is read-only by design. Any path that bypasses this restriction is a failure. | Unit/diagnostic coverage and real boot evidence. |
| HDMI display mode | Partial | Stub display initialization and 1080p output are the primary acceptance path; EDID/HPD variants and 4K require separate tests. | Do not treat an HDMI signal as a tested desktop. |
| Warmboot | Safety-sensitive | Warmboot is available only after DMA quiescence and diagnostic protocol acceptance. A lost SSH connection is expected; a hardware reset is not. | Verify UART evidence after return: stub entry, bridge reset and unmute. |

