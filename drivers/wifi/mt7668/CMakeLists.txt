#
# PROJECT:     LiberNT MediaTek MT7668 SDIO Native 802.11 Miniport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     MT7668 SDIO Native Wi-Fi miniport build rules
# COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
#
# The MediaTek firmware (mt7668_patch_e2_hdr.bin, WIFI_RAM_CODE_MT7668.bin,
# WIFI_RAM_CODE2_SDIO_MT7668.bin) is not part of the tree; place it in
# %SystemRoot%\System32\drivers\mediatek\.
#

add_definitions(
    -DNDIS620_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_DRIVER=1)

list(APPEND SOURCE
    mt7668.c
    hw.c
    mlme.c
    datapath.c
    log.c
    oid.c
    sdio.c
    fw.h
    mt7668.h)

add_library(mt7668 MODULE ${SOURCE} mt7668.rc)
set_module_type(mt7668 kernelmodedriver)
target_link_libraries(mt7668 sdbuslib)
add_importlibs(mt7668 ndis ntoskrnl hal)
add_cd_file(TARGET mt7668 DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(mt7668 netmt7668.inf)
