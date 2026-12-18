#
# PROJECT:     LiberNT MediaTek MT7668 SDIO Bluetooth transport
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     MT7668 SDIO Function 2 Bluetooth BTHX transport build rules
# COPYRIGHT:   Copyright 2026 LiberNT PS4 port contributors
#
# MediaTek BT patch firmware (mt7668pr2h.bin or mt7668_patch_e2_hdr.bin) is not
# part of the tree; place it in %SystemRoot%\System32\drivers\mediatek\.
#

cmake_minimum_required(VERSION 3.22)

list(APPEND SOURCE
    btmtksdio.c
    btmtksdio_hw.c
    btmtksdio_log.c
    btmtksdio.h)


include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(btmtksdio C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(btmtksdio
    SOURCES ${SOURCE} btmtksdio.rc
    IMPORTS ntoskrnl hal
    STATIC sdbuslib wdmguid)
