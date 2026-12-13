# AHCI status

Baikal AHCI is implemented as patches to LiberNT PCI, StorPort and StorAHCI. The internal Orbis HDD path is intentionally read-only; the driver uses polled completion where normal interrupt routing is unavailable.

Discovery and read diagnostics have console evidence. Internal-disk write rejection, external USB/SATA media interaction and reboot persistence remain required regression checks.

