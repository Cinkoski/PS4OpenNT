# Boot stub status

## Implemented

Freestanding 64-bit stub, minimal UEFI services, memory/ACPI/GOP/console services, PE/image loading, initramfs/FAT/exFAT/USB/WIM handling, PS4 PCI/ICC/display initialization, HDMI bridge path, storage diagnostics and warmboot recovery.

## Works

The stub has produced the PS4 display/boot path and loaded LiberNT from USB. Host tests cover memory, file systems, PE loading, ACPI, console, display, ICC and warmboot state machines.

## Limitations

The console's final visible desktop and audio require physical observation; QEMU/SSH alone is not acceptance. Stub size, firmware-free boot, bridge variant and display timing must be checked after each source rebuild.

