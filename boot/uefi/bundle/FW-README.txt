PS4OpenNT firmware folder (C:\FW)

Copy the firmware files for your console here, directly in this folder, with
the exact names below, then restart. The system is designed to start without
them: the desktop is then drawn by the CPU, and Wi-Fi and Bluetooth stay
unavailable. A damaged file is rejected; replace it, or delete it.

GPU, PS4 and PS4 Slim (PCI ID 1002:9920, 1002:9922, 1002:9923)
  Needed for GPU acceleration (all five):
    liverpool_sdma.bin  liverpool_rlc.bin  liverpool_pfp.bin
    liverpool_ce.bin    liverpool_me.bin
  Optional:
    liverpool_sdma1.bin (second copy engine)
    liverpool_mec.bin   liverpool_mec2.bin (compute)
    liverpool_refresh_uvd.bin (video decoding, 1002:9923 only, off by default)

GPU, PS4 Pro (PCI ID 1002:9924)
  Needed for GPU acceleration (all five):
    gladius_sdma.bin    gladius_rlc.bin    gladius_a_pfp.bin
    gladius_a_ce.bin    gladius_a_me.bin
  Optional:
    gladius_sdma1.bin (second copy engine)
    gladius_a_mec.bin   gladius_a_mec2.bin (compute)
    gladius_b_pfp.bin   gladius_b_ce.bin   gladius_b_me.bin
    gladius_b_mec.bin   gladius_b_mec2.bin (tried first on "B" chips)

Wi-Fi, consoles with a MediaTek MT7668
  Needed (all three):
    mt7668_patch_e2_hdr.bin (mt7668_patch_e1_hdr.bin on E1 chips)
    WIFI_RAM_CODE_MT7668.bin
    WIFI_RAM_CODE2_SDIO_MT7668.bin
  Optional calibration data:
    EEPROM_MT7668.bin (EEPROM_MT7668_e1.bin on E1 chips)

Bluetooth, consoles with a MediaTek MT7668
  Needed (one of them):
    mt7668_patch_e2_hdr.bin  or  mt7668pr2h.bin
