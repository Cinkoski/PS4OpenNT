# Copyright 2026 LiberNT Project
# SPDX-License-Identifier: GPL-3.0-or-later


cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4icc C RC)
include(Ps4OpenNT)

ps4_add_kernel_driver(ps4icc
    SOURCES ps4icc.c ps4icc.rc
    IMPORTS ntoskrnl hal
    STATIC wdmguid)
