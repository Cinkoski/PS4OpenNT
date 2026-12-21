# Boot stub status

## Implemented

Freestanding 64-bit stub, minimal UEFI services, memory/ACPI/GOP/console services, PE/image loading, writable initramfs and FAT12/16/32 SimpleFileSystem volumes, GPT/MBR partitions, Disk I/O, Driver Binding, USB/WIM handling, PS4 PCI/ICC/display initialization, HDMI bridge path, storage diagnostics and warmboot recovery.

The boot manager consumes volatile `BootNext`, `BootOrder` and `Boot####` variables, passes `LoadedImage` options and falls back to `\EFI\BOOT\BOOTX64.EFI` on connected filesystem volumes. `OpenProtocol` usage is tracked for driver/controller lifecycle operations.

## Works

The stub has produced the PS4 display/boot path and loaded LiberNT from USB. Host tests cover memory, file systems, PE loading, MBR/GPT binding, FAT reads/writes, ACPI, console, display, ICC and warmboot state machines. QEMU boots a non-LiberNT x64 EFI application directly from a USB FAT partition and verifies `LoadedImage` options plus SFS writes.

## Limitations

There is no PS4 NVRAM backend: UEFI variables and boot entries are valid only for the current boot. exFAT is read-only and available to the WIM loader, not exposed as a writable SimpleFileSystem. The console's final visible desktop and audio require physical observation; QEMU/SSH alone is not acceptance. Stub size, firmware-free boot, bridge variant and display timing must be checked after each source rebuild.

