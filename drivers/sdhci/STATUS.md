# SDHCI status

The PS4 SD host is implemented by the repo-owned PCI and `sdbus.sys` trees in `drivers/platform/ps4pci/` and `drivers/sdhci/sdbus/`. It provides the polled PIO path for MT7668 function-1/function-2 access.

Earlier evidence covers SDIO card discovery and basic function operation. Wi-Fi/Bluetooth coexistence and IRQ/polling latency remain open. The replaced PCI/SD bus modules build directly from the staged LiberNT SDK.

