# PS4 platform integration status

## Implemented

PS4 PCI topology, start date without an RTC, debug log on the UART, power-off and reset through the EMC, HAL timer integration, ICC control handoff, warmboot kernel entry and southbridge INF/device naming.

## Works

The qualified PS4 Slim boot path has reached LiberNT with working 1080p display, input and PS4 devices. Warmboot has entered the stub without a hardware reset and restored the bridge/video path in selected runs.

## Limitations

The boot stub publishes an ACPI HPET table for the HAL timer calibration. The timer itself is confirmed on Baikal; booting LiberNT with the published table, and the HPET address of Aeolia and Belize, are not. The FADT flag for the missing CMOS RTC, and the start date and UART log of `pci.sys`, have no console evidence yet; the console keeps no time while it is off. The warmboot gate must not be used when DMA or an unconfirmed fence remains pending. Older/Pro southbridge variants require their own acceptance. A warm restart that fails after the shutdown has started falls back to a cold reset through the EMC; this fallback has no console evidence yet. Power-off and reset moved from the HAL to `pci.sys`, with a 30 second limit for devices that hang; neither these nor the restart after a crash have run on a console yet, and Aeolia and Belize are untested. A crash before `pci.sys` loads, and the restart command of the kernel debugger outside a crash, leave the console halted. The internal disk remains read-only.

