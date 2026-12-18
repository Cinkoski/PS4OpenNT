# Copyright 2026 LiberNT Project
# SPDX-License-Identifier: GPL-3.0-or-later


cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4ctl C RC)
include(Ps4OpenNT)

ps4_add_console(ps4ctl UNICODE
    SOURCES ps4ctl.c ps4ctl.rc
    IMPORTS advapi32 msvcrt kernel32 ntdll
    STATIC msvcrtex oldnames)
