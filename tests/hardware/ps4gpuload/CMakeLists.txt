# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4gpuload C)
include(Ps4OpenNT)

ps4_add_console(ps4gpuload
    SOURCES
        main.c
        desktop.c
        direct3d.c
    IMPORTS user32 gdi32 advapi32 msvcrt kernel32)
