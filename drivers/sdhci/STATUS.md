# SDHCI status

The PS4 SD host is implemented in the patched LiberNT `pci` and `sdbus` trees; there is no duplicated standalone SDHCI driver. It provides the polled PIO path for MT7668 function-1/function-2 access.

Earlier evidence covers SDIO card discovery and basic function operation. Wi-Fi/Bluetooth coexistence and IRQ/polling latency remain open. All source lives in `integration/libernt/patches/` and the PCI/SD bus targets copied into the clean build.

