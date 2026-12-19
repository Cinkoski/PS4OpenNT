# USB xHCI status

The PS4 Baikal xHCI stack is source-owned under `drivers/platform/ps4pci/` and `drivers/usb-xhci/`. `pci.sys`, `usbport.sys`, `usbxhci.sys`, `usbhub.sys` and `usbstor.sys` build as independent replacements from the staged LiberNT SDK.

Console evidence covers keyboard/mouse and USB-root boot paths. Power, hub and storage edge cases need fresh regression runs against the final tree.

Baikal controllers without an assigned interrupt use polling when the PCI platform interrupt interface is unavailable. This fallback was used in the successful console boot; the platform interrupt provider and the cleaned-up build still require console validation.

In an earlier boot a USB timer remained pending while CPU 0 spun at IRQL 2 on the polled StorPort adapter's NoInterruptLock, with KiTimerExpireDpc queued. StorAHCI's polled half-duplex HwStartIo was found to acquire that lock recursively; it now relies on StorPort's acquisition, while full-duplex retains its own. A host test reproduces the recursion against the original code. After deploying the fix, the console reached the desktop, the reset and retry waits completed, and the internal disk reported a successful first LBA0 read. The sampled caller and lock owner were not independently identified, so the exact earlier lock chain remains unconfirmed. The temporary clock-tracing workers and kernel hook have been removed from the source; a console boot without them remains to be verified.

The USB SSD bridge (174c:235c) enumerated. The USB 2.0 hub (2109:2811) initially returned STALL for its configuration descriptor but enumerated on retry; devices behind hubs were subsequently detected. The cause of the initial STALL remains unknown. PS4GPU could not open the external SDMA and GFX firmware, and the same log contains repeated GPU fault/TDR reports; their connection requires investigation.

Polling waits now use elapsed time and signed relative delay intervals. The previous unsigned interval expressions could become absolute deadlines in the past, so their iteration limits did not guarantee the intended duration. Host tests exercise a coarse clock; the corrected waits need a console boot.

The IRQ-less Baikal path now samples short (`<= 64 KiB`) bulk/control transfers every 100 us during a bounded 1 ms completion window. Transfers queued by a BOT completion callback are drained in the same completion flush instead of waiting for the next 1 ms controller tick. On PS4, three 256-read runs averaged about 0.44 ms (8.8 MiB/s) for uncached 4 KiB reads, down from the 1.14 ms baseline (3.4 MiB/s); 64 KiB and 1 MiB throughput remained stable at about 13 MiB/s and 31 MiB/s.

