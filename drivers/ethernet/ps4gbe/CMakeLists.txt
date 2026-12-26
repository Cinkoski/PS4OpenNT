# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4gbe C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(ps4gbe
    SOURCES ps4gbe.c ps4gbe.rc
    IMPORTS ndis hal ntoskrnl
    DEFINITIONS NDIS_MINIPORT_DRIVER NDIS630_MINIPORT=1)
