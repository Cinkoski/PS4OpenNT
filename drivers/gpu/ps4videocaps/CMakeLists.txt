# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4videocaps C)
include(Ps4OpenNT)

ps4_add_ps4kmt(ps4kmt)
ps4_add_console(ps4videocaps
    SOURCES ps4videocaps.c
    IMPORTS
        d3d9 d3d11 d3d12 dxva2 mfplat user32 ole32 msvcrt kernel32
    STATIC dxguid uuid mfuuid
    LOCAL ps4kmt)
