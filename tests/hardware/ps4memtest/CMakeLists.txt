# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4memtest CXX C)
include(Ps4OpenNT)

ps4_add_console(ps4memtest
    SOURCES main.cpp
    IMPORTS msvcrt kernel32
    STATIC uuid)
# The SDK's stdio.h redeclares two imported functions as inline in C++.
target_compile_options(ps4memtest PRIVATE -Wno-ignored-attributes)
