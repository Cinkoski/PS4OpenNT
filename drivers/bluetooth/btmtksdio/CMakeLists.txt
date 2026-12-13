#
# PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     MT7668 SDIO Function 2 Bluetooth BTHX transport build rules
# COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
#
# MediaTek BT patch firmware (mt7668pr2h.bin or mt7668_patch_e2_hdr.bin) is not
# part of the tree; place it in %SystemRoot%\System32\drivers\mediatek\.
#

list(APPEND SOURCE
    btmtksdio.c
    btmtksdio_hw.c
    btmtksdio_log.c
    btmtksdio.h)

add_library(btmtksdio MODULE ${SOURCE} btmtksdio.rc)
set_module_type(btmtksdio kernelmodedriver)
target_link_libraries(btmtksdio sdbuslib wdmguid)
add_importlibs(btmtksdio ntoskrnl hal)
add_cd_file(TARGET btmtksdio DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(btmtksdio btmtksdio.inf)
