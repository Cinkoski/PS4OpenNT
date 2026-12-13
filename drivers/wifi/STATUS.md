# Wi-Fi status

## Implemented

MT7668 SDIO Native 802.11 miniport, scan/connect, firmware and EEPROM loading, WPA2 plumbing, NDIS/OID handling and PIO/descriptor diagnostics.

## Works

Host tests and earlier console observations cover SDIO identification, ECO selection and portions of firmware initialization.

## Does not work or is unqualified

End-to-end scan, association, WPA2, DHCP and sustained transfer must be requalified for the current source. The driver depends on externally supplied patch, RAM and EEPROM/calibration files. Missing files are an explicit driver failure.

