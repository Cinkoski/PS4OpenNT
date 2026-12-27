# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4audiotone C)
include(Ps4OpenNT)

ps4_add_console(ps4audiotone
    SOURCES ps4audiotone.c
    IMPORTS msvcrt kernel32)
