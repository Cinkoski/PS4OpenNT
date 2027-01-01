# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.22)

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Ps4OpenNTBootstrap.cmake")
project(ps4d3d11test CXX C)
include(Ps4OpenNT)

ps4_add_console(ps4d3d11test
    SOURCES
        main.cpp
        gates.cpp
        geometry.cpp
        streamout.cpp
        srv.cpp
        formats.cpp
        limits.cpp
        mips.cpp
        msaa.cpp
        queries.cpp
        sync.cpp
        tess.cpp
        cs.cpp
        fl11.cpp
        omuav.cpp
        linkage.cpp
    IMPORTS advapi32 msvcrt kernel32
    STATIC uuid)
# The SDK's stdio.h redeclares two imported functions as inline in C++.
target_compile_options(ps4d3d11test PRIVATE -Wno-ignored-attributes)
