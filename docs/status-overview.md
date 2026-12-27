# Repository status overview

This table summarizes source availability, not a complete hardware qualification.

| Component | Source in this repository | Current evidence | Main blocker |
| --- | --- | --- | --- |
| Boot stub | `boot/uefi/` | Host unit suite and stub build pass; 1080p console path previously exercised | Fresh end-to-end boot/image and visible display/audio validation |
| Platform/HAL/ICC | `drivers/platform/`, `drivers/icc/`, residual core patch | Hardware monitoring and selected warmboot/boot behavior observed | DMA quiescence and per-revision qualification |
| GPU/WDDM | repo-owned `drivers/gpu/` modules | Hardware self-tests, D3D/OpenGL and residency cases observed | Chrome/Steam presentation, slow residency recovery, final SDMA-isolated path |
| Video decode | `drivers/gpu/ps4gpu`, `ps4kmt` | H.264/DXVA2 exposure and selected decoded frames observed | Current firmware/profile build qualification |
| HDMI audio | GPU/boot bridge plus repo-owned HDA drivers | Routing and audible output observed | Continuous stream gaps and endpoint behavior |
| GbE | `drivers/ethernet/` | Physical bring-up and packet path observed | Sustained traffic/reconnect/sleep qualification |
| MT7668 Wi-Fi | `drivers/wifi/` | SDIO/ECO/firmware-init observations | End-to-end association/WPA2/DHCP on final source |
| Bluetooth | `drivers/bluetooth/` | FN2, firmware and HCI PDO startup observed | Pairing/profiles and coexistence qualification |
| AHCI/SDHCI/xHCI | Repo-owned replacement modules | Core PS4 boot/input/storage paths observed | Final-source host and console regressions |

The full set is source-buildable. Console results apply only to the exact binary/build pair and PS4 revision that produced them.

