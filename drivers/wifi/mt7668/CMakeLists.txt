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


cmake_minimum_required(VERSION 3.22)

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

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(mt7668 C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(mt7668
    SOURCES ${SOURCE} mt7668.rc
    IMPORTS ndis ntoskrnl hal
    STATIC sdbuslib
    DEFINITIONS
        NDIS620_MINIPORT
        NDIS_MINIPORT_DRIVER
        NDIS_LEGACY_DRIVER=1)
