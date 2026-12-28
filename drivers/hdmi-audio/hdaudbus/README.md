# hdaudbus

HD Audio bus driver, built as `hdaudbus.sys` for the PS4 HDMI audio path. The codec driver is in [`../hdaudio/`](../hdaudio/); see the HDMI audio [status](../STATUS.md) and [plan](../PLAN.md).

The source was extracted from LiberNT (`drivers/wdm/audio/hdaudbus`, recorded in [`ORIGIN.tsv`](../../ORIGIN.tsv)). The license of the CoolStar code is in [`LICENSE.txt`](LICENSE.txt); other files keep their own headers.

## Upstream compatibility notes

The list below is the upstream HD Audio Bus Driver description for Intel Skylake and newer. It has not been verified by PS4OpenNT and does not describe PS4 hardware.

* Exposes HD Audio devices
	* Compatible with VMWare, QEMU, and Intel Skylake / Kaby Lake / Apollo Lake / Gemini Lake / Comet Lake / Tiger Lake / Jasper Lake / Alder Lake(-N) / Raptor Lake
	* Compatible with Windows default codec driver (QEMU / VMWare)
	* Compatible with Intel Display Audio driver (Intel Lakes, and Intel Haswell / Broadwell)
	* Compatible with Realtek ALC283 driver (Intel Haswell / Broadwell)
	* Compatible with NVIDIA RTX 30-40 Series (HDMI Audio)
	* Compatible with Asus TUF Gaming X570 Plus (AMD Ryzen 5000)
	* Compatible with Asus ROG Strix B850-A Gaming Wifi (AMD Ryzen 9000)
* Support accessing AudioDSP on Intel platforms
* Compatible with csaudiosstavs and csaudiointcsof
* Working Sleep / Wake
* Compatible with Windows 10 / 11 64-bit
