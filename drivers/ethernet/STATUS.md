# Ethernet status

## Implemented

Polled NDIS 6.30 Baikal `ps4gbe` support, descriptor rings, PHY/MDIO setup, PCI/INF registration and host diagnostics.

## Works

GbE bring-up and packet operation have been exercised on the PS4 path. It does not require an external firmware blob.

## Limitations

Interrupt routing is not assumed; the driver uses the qualified polled path. Sustained throughput, reconnect, sleep and all Pro/Aeolia/Belize topology variants need fresh acceptance runs.

