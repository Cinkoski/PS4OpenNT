# AHCI status

Baikal AHCI is implemented by repo-owned `pci.sys`, `storport.sys` and `storahci.sys` sources under `drivers/platform/`, `drivers/ahci/storport/` and `drivers/ahci/storahci/`. The internal Orbis HDD path is intentionally read-only; the drivers use polled completion where normal interrupt routing is unavailable.

Discovery and read diagnostics have console evidence. Internal-disk write rejection, external USB/SATA media interaction and reboot persistence remain required regression checks.

