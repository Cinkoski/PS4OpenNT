# USB xHCI status

The PS4 Baikal xHCI changes are integration patches to LiberNT PCI, `usbport` and `usbxhci`; the source is not duplicated here. The design supplies polled operation for PS4 controllers and USB boot/input support.

Console evidence covers keyboard/mouse and USB-root boot paths. Power, hub and storage edge cases need fresh regression runs against the final tree.

